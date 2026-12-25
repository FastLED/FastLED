#include "fl/math/wave/wave_row_kernel.h"

#include "fl/math/math.h"
#include "fl/stl/compiler_control.h"
#include "platforms/wave_simd.h"

namespace fl {
namespace wave_detail {

void updateWaveRowScalar(const WaveRow2D& row, fl::size first) FL_NO_EXCEPT {
    // The row pointers are marked FL_RESTRICT_PARAM so the optimizer knows
    // curr and next don't alias and can interleave loads across iterations.
    const i16* FL_RESTRICT_PARAM row_above = row.above.data();
    const i16* FL_RESTRICT_PARAM row_curr = row.curr.data();
    const i16* FL_RESTRICT_PARAM row_below = row.below.data();
    fl::span<i16> next_cells = row.next;  // span::data() is deep-const.
    i16* FL_RESTRICT_PARAM row_next = next_cells.data();
    const fl::size end = row.curr.size() - 1;
    const i32 courant = row.courantSqQ15;
    const i32 decay = row.dampDecayQ15;
    const i32 floor_q15 = row.floorQ15;
    const bool nine_point = row.ninePoint;

    for (fl::size i = first; i < end; ++i) {
        const i32 c = row_curr[i];
        i32 laplacian;
        if (nine_point) {
            // 9-point isotropic Laplacian, scaled up by 6 to keep
            // everything in integer arithmetic:
            //   6 * lap = (NW+NE+SW+SE) + 4*(N+S+E+W) - 20*C
            // The /6 is folded into the term computation below so we
            // pay it once per cell rather than four times.
            const i32 diag = (i32)row_above[i - 1] + row_above[i + 1] +
                             row_below[i - 1] + row_below[i + 1];
            const i32 nbr = (i32)row_above[i] + row_below[i] +
                            row_curr[i - 1] + row_curr[i + 1];
            laplacian = diag + nbr * 4 - 20 * c;
        } else {
            // Standard 5-point Laplacian: N + S + E + W - 4*C.
            laplacian = (i32)row_curr[i + 1] + row_curr[i - 1] +
                        row_above[i] + row_below[i] - c * 4;
        }
        // Promote to i64 before the multiply. With the 2D CFL clamp at
        // 0.5, the 5-point worst case product is ~4.3e9 and the
        // 9-point (scaled by 6, so |lap| ~6x larger) is ~2.6e10 — both
        // past i32 max (2.15e9). The i64 promote also acts as a safety
        // net if the clamp is ever regressed.
        const i64 product = static_cast<i64>(courant) * laplacian;
        i32 term;
        if (nine_point) {
            // Undo the x6 scaling on the 9-point Laplacian here.
            // Integer division by a compile-time-constant 6 is lowered
            // to a reciprocal-multiply on Cortex-M4+ and to a small
            // shift+add on AVR; either way it's well under the cost
            // of computing the Laplacian itself.
            term = static_cast<i32>((product >> 15) / 6);
        } else {
            term = static_cast<i32>(product >> 15);
        }
        // f = -next + 2 * curr + courantSq * laplacian.
        i32 f = -(i32)row_next[i] + c * 2 + term;

        // Apply damping with the precomputed Q15 decay multiplier —
        // see WaveSimulation1D_Real::update() for the rationale.
        f = static_cast<i32>((static_cast<i64>(f) * decay) >> 15);

        // Clamp f into [floor, 32767] in a single step — subsumes both
        // the Q15 saturation clamp and the half-duplex zero pass.
        row_next[i] = static_cast<i16>(
            fl::clamp(f, floor_q15, static_cast<i32>(32767)));
    }
}

#if FL_WAVE_SIMD_HAS_128

// Exact (q15 * x) >> 15 per 32-bit lane without a 64-bit product. With
// x = hi * 2^15 + lo and 0 <= lo < 2^15:
//   (q15 * x) >> 15 == q15 * hi + ((q15 * lo) >> 15)
// Both products fit in i32 for a Q15 multiplier in [0, 32767] and |x| < 2^30.
// hi and lo both fit in i16, so each product is one 16-bit multiply-add.
template <typename Simd>
FASTLED_FORCE_INLINE typename Simd::Vec
mulQ15(typename Simd::Vec x, typename Simd::Vec q15,
       typename Simd::Vec low15) FL_NO_EXCEPT {
    return Simd::addI32(
        Simd::madd(Simd::sra15I32(x), q15),
        Simd::sra15I32(Simd::madd(Simd::bitAnd(x, low15), q15)));
}

// The part of the update that runs on 32-bit lanes, i.e. on half a register
// of cells. `two_c_minus_next` is 2 * curr - next.
template <typename Simd, bool kNinePoint>
FASTLED_FORCE_INLINE typename Simd::Vec
advanceHalf(typename Simd::Vec laplacian, typename Simd::Vec two_c_minus_next,
            typename Simd::Vec courant, typename Simd::Vec decay,
            typename Simd::Vec low15) FL_NO_EXCEPT {
    typename Simd::Vec term = mulQ15<Simd>(laplacian, courant, low15);
    if (kNinePoint) {
        // Exact in float: |term| < 2^20 converts without rounding, and a
        // non-integral term / 6 is at least 1/6 away from an integer, far
        // more than the rounding error of the quotient. Truncates toward
        // zero like the integer division in the scalar row.
        term = Simd::div6I32(term);
    }
    return mulQ15<Simd>(Simd::addI32(two_c_minus_next, term), decay, low15);
}

// Updates whole registers of cells from `first` and returns the first cell
// that is left over.
template <typename Simd, bool kNinePoint>
fl::size updateWaveRowSimd(const WaveRow2D& row, fl::size first) FL_NO_EXCEPT {
    using Vec = typename Simd::Vec;
    const i16* above = row.above.data();
    const i16* curr = row.curr.data();
    const i16* below = row.below.data();
    fl::span<i16> next_cells = row.next;
    i16* next = next_cells.data();
    const fl::size end = row.curr.size() - 1;

    // Q15 multipliers sit in the low i16 of each 32-bit lane; the high i16 is
    // zero, so madd() ignores the upper half of the other operand.
    const Vec courant = Simd::set1I32(row.courantSqQ15);
    const Vec decay = Simd::set1I32(row.dampDecayQ15);
    const Vec floor_q15 = Simd::set1I16(row.floorQ15);
    const Vec low15 = Simd::set1I32(0x7fff);
    const Vec one = Simd::set1I16(1);
    const Vec four = Simd::set1I16(4);
    const Vec center = Simd::set1I16(kNinePoint ? -20 : -4);
    const Vec zero = Simd::set1I16(0);
    // The i16 pair (2, -1), to form 2 * curr - next from zipped (curr, next).
    const Vec two_minus_one = Simd::zipLo(Simd::set1I16(2), Simd::set1I16(-1));

    fl::size i = first;
    for (; i + Simd::kLanes16 <= end; i += Simd::kLanes16) {
        const Vec n = Simd::load(above + i);
        const Vec s = Simd::load(below + i);
        const Vec w = Simd::load(curr + i - 1);
        const Vec e = Simd::load(curr + i + 1);
        const Vec c = Simd::load(curr + i);
        const Vec prev = Simd::load(next + i);

        const Vec weight = kNinePoint ? four : one;
        Vec lap_lo = Simd::addI32(
            Simd::addI32(Simd::madd(Simd::zipLo(n, s), weight),
                         Simd::madd(Simd::zipLo(w, e), weight)),
            Simd::madd(Simd::zipLo(c, zero), center));
        Vec lap_hi = Simd::addI32(
            Simd::addI32(Simd::madd(Simd::zipHi(n, s), weight),
                         Simd::madd(Simd::zipHi(w, e), weight)),
            Simd::madd(Simd::zipHi(c, zero), center));
        if (kNinePoint) {
            const Vec nw = Simd::load(above + i - 1);
            const Vec ne = Simd::load(above + i + 1);
            const Vec sw = Simd::load(below + i - 1);
            const Vec se = Simd::load(below + i + 1);
            lap_lo = Simd::addI32(
                lap_lo, Simd::addI32(Simd::madd(Simd::zipLo(nw, ne), one),
                                     Simd::madd(Simd::zipLo(sw, se), one)));
            lap_hi = Simd::addI32(
                lap_hi, Simd::addI32(Simd::madd(Simd::zipHi(nw, ne), one),
                                     Simd::madd(Simd::zipHi(sw, se), one)));
        }

        const Vec lo = advanceHalf<Simd, kNinePoint>(
            lap_lo, Simd::madd(Simd::zipLo(c, prev), two_minus_one), courant,
            decay, low15);
        const Vec hi = advanceHalf<Simd, kNinePoint>(
            lap_hi, Simd::madd(Simd::zipHi(c, prev), two_minus_one), courant,
            decay, low15);
        // The saturating pack is the upper clamp.
        Simd::store(next + i,
                    Simd::maxI16(Simd::packSatI32(lo, hi), floor_q15));
    }
    return i;
}

template <bool kNinePoint>
fl::size updateWaveRowVectors(const WaveRow2D& row) FL_NO_EXCEPT {
    fl::size i = 1;
#if FL_WAVE_SIMD_HAS_256
    i = updateWaveRowSimd<WaveSimd256, kNinePoint>(row, i);
#endif
    return updateWaveRowSimd<WaveSimd128, kNinePoint>(row, i);
}

void updateWaveRow(const WaveRow2D& row) FL_NO_EXCEPT {
    const fl::size rest = row.ninePoint ? updateWaveRowVectors<true>(row)
                                        : updateWaveRowVectors<false>(row);
    updateWaveRowScalar(row, rest);
}

#elif defined(FL_WAVE_SIMD_HAS_ROW)

void updateWaveRow(const WaveRow2D& row) FL_NO_EXCEPT {
    updateWaveRowScalar(row, WaveRowPie::updateRow(row));
}

#else

void updateWaveRow(const WaveRow2D& row) FL_NO_EXCEPT {
    updateWaveRowScalar(row);
}

#endif  // FL_WAVE_SIMD_HAS_128

}  // namespace wave_detail
}  // namespace fl
