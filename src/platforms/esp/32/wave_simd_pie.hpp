#pragma once

// IWYU pragma: private

/// @file wave_simd_pie.hpp
/// ESP32-S3 PIE backend for the 2D wave row kernel. See platforms/wave_simd.h.
///
/// Unlike the x86 and NEON backends this one replaces the whole row loop. GCC
/// has no type or register class for the PIE q registers, so a backend made
/// of one function per operation would load and store memory around every
/// instruction.
///
/// The gate is the chip, not <xtensa/tie/xt_PIE.h>: the ESP32-S3 GCC toolchains
/// lack that header, but their assembler accepts `ee.*` without it.
///
/// PIE state belongs to a coprocessor that FreeRTOS saves per task, like the
/// FPU. Do not run this from an interrupt handler.
///
/// Checked under QEMU esp-develop-9.2.2-20261109. The 20250817 build cannot run
/// this: it lacks ee.st.qacc_* and overwrites qs0 in ee.src.q. Neither models
/// the lazy PIE context switch, so there two preempting tasks corrupt each other.

#include "platforms/esp/is_esp.h"

#if defined(FL_IS_ESP_32S3) && defined(__XTENSA__) && defined(__GNUC__) && \
    !defined(__clang__)

#include "fl/math/wave/wave_row_kernel.h"
#include "fl/stl/align.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/cstring.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"

#define FL_WAVE_SIMD_HAS_ROW

namespace fl {
namespace wave_detail {

/// Eight cells per block, computed in the eight 40-bit lanes of QACC.
///
/// The TRM defines ee.srcmb.s16.qacc as `QACC >>= shift; q = sat16(QACC)`.
/// The shifted, unsaturated value stays in QACC, and both kernels rely on it.
struct WaveRowPie {
    static constexpr fl::size kCells = 8;
    static constexpr fl::size kChunkCells = 64;

    // The first cell of a block in each row.
    struct Cursor {
        const i16* above;
        const i16* curr;
        const i16* below;
        const i16* next;
    };

    /// Updates cells from 1 and returns the first cell left for the scalar
    /// row: the end of the row, or 1 when this backend cannot take the row.
    static fl::size updateRow(const WaveRow2D& row) FL_NO_EXCEPT {
        const fl::size end = row.curr.size() - 1;
        const fl::size width = end - 1;
        // The bounds on the multipliers are the documented contract of
        // WaveRow2D. The kernels are exact only inside them.
        if (width < kCells || row.courantSqQ15 < 0 ||
            row.courantSqQ15 > 16383 || row.dampDecayQ15 < 0) {
            return 1;
        }
        fl::span<i16> next_cells = row.next;  // span::data() is deep-const.
        i16* next = next_cells.data();

        // PIE has no unaligned store, so blocks go through an aligned buffer.
        // The last partial block overlaps the one before it. Compute it first,
        // while `next` still holds the previous step for all of its cells.
        const fl::size rest = width % kCells;
        FL_ALIGNAS(16) i16 tail[kCells];
        if (rest != 0) {
            updateBlocks(row, end - kCells, tail);
        }
        FL_ALIGNAS(16) i16 out[kChunkCells];
        const fl::size whole_end = end - rest;
        for (fl::size i = 1; i < whole_end;) {
            fl::size cells = whole_end - i;
            if (cells > kChunkCells) {
                cells = kChunkCells;
            }
            updateBlocks(row, i, fl::span<i16>(out, cells));
            fl::memcpy(next + i, out, cells * sizeof(i16));
            i += cells;
        }
        if (rest != 0) {
            fl::memcpy(next + whole_end, tail + (kCells - rest),
                       rest * sizeof(i16));
        }
        return end;
    }

  private:
    // `out` is 16-byte aligned and holds a whole number of blocks.
    static void updateBlocks(const WaveRow2D& row, fl::size first,
                             fl::span<i16> out) FL_NO_EXCEPT {
        const fl::size blocks = out.size() / kCells;
        const Cursor at = {row.above.data() + first, row.curr.data() + first,
                           row.below.data() + first, row.next.data() + first};
        if (row.ninePoint) {
            ninePoint(row, at, blocks, out.data());
        } else {
            fivePoint(row, at, blocks, out.data());
        }
    }

    // Shared notes for both kernels.
    //
    // Unaligned loads: ee.ld.128.usar.* loads the aligned 16 bytes that hold
    // the address and records the misalignment; a second load gets the 16
    // bytes holding the last wanted byte, and ee.src.q joins them. The second
    // load is at +15 (+17 when the next cell over is wanted too), never +16,
    // so no aligned word without a wanted byte in it is touched. For cells
    // i-1 and i, ee.srci.2q moves the pair down by one cell so that the same
    // ee.src.q yields the second vector.
    //
    // Damping, with T the scaled Laplacian term:
    //   next = sat16(((T + 2 * curr - next) * decay) >> 15), then the floor.
    // T is at most 18 bits, so it is carried as a sum of i16 vectors, each
    // multiplied by decay into the 40-bit lanes.

    // T = (courant * (n + s + w + e - 4c)) >> 15. |T| <= 131065, so T is
    // exactly the sum of four successive saturated extractions.
    FL_NO_INLINE static void fivePoint(const WaveRow2D& row, Cursor at,
                                       fl::size blocks,
                                       i16* out) FL_NO_EXCEPT {
        const i16 k[6] = {
            row.courantSqQ15,
            row.dampDecayQ15,
            -1,
            // Per block from here on.
            static_cast<i16>(-2 * row.courantSqQ15),
            static_cast<i16>(0u - static_cast<u32>(row.dampDecayQ15)),
            row.floorQ15,
        };
        const i16* kp = k;
        const i16* west = at.curr - 1;
        i32 shift;
        asm volatile(
            "ee.vldbc.16.ip q7, %[k], 2\n"  // courant
            "ee.vldbc.16.ip q6, %[k], 2\n"  // decay
            "ee.vldbc.16.ip q5, %[k], 2\n"  // -1
            "1:\n"
            // QACC = courant * (n + s + w + e - 4c); q3 = c.
            "ee.zero.qacc\n"
            "ee.ld.128.usar.xp q0, %[n], %[p15]\n"
            "ee.vld.128.ip q1, %[n], 0\n"
            "ee.src.q q0, q0, q1\n"
            "ee.ld.128.usar.xp q2, %[s], %[p15]\n"
            "ee.vmulas.s16.qacc.ld.ip q1, %[s], 0, q0, q7\n"
            "ee.src.q q2, q2, q1\n"
            "ee.ld.128.usar.xp q0, %[w], %[p17]\n"
            "ee.vmulas.s16.qacc.ld.xp q1, %[w], %[m13], q2, q7\n"
            "ee.src.q q2, q0, q1\n"
            "ee.srci.2q q1, q0, 1\n"
            "ee.src.q q3, q0, q1\n"
            "ee.ld.128.usar.xp q0, %[w], %[p15]\n"
            "ee.vmulas.s16.qacc.ld.xp q1, %[w], %[m3], q2, q7\n"
            "ee.src.q q0, q0, q1\n"
            "ee.vldbc.16.ip q2, %[k], 2\n"  // -2 * courant
            "ee.vmulas.s16.qacc q0, q7\n"
            "ee.vmulas.s16.qacc q3, q2\n"
            "ee.vmulas.s16.qacc q3, q2\n"
            // T = q0 + q1 + q2 + q4.
            "movi %[sh], 15\n"
            "ee.srcmb.s16.qacc q0, %[sh], 0\n"
            "movi %[sh], 0\n"
            "ee.vmulas.s16.qacc q0, q5\n"
            "ee.srcmb.s16.qacc q1, %[sh], 0\n"
            "ee.vmulas.s16.qacc q1, q5\n"
            "ee.srcmb.s16.qacc q2, %[sh], 0\n"
            "ee.vmulas.s16.qacc q2, q5\n"
            "ee.srcmb.s16.qacc q4, %[sh], 0\n"
            // Damping, saturation and floor.
            "ee.zero.qacc\n"
            "ee.vmulas.s16.qacc q0, q6\n"
            "ee.vmulas.s16.qacc q1, q6\n"
            "ee.vmulas.s16.qacc q2, q6\n"
            "ee.vmulas.s16.qacc q4, q6\n"
            "ee.ld.128.usar.xp q0, %[prev], %[p15]\n"
            "ee.vmulas.s16.qacc.ld.ip q1, %[prev], 0, q3, q6\n"
            "ee.vmulas.s16.qacc q3, q6\n"
            "ee.src.q q0, q0, q1\n"
            "ee.vldbc.16.ip q2, %[k], 2\n"  // -decay
            "ee.vldbc.16.ip q4, %[k], 0\n"  // floor
            "ee.vmulas.s16.qacc q0, q2\n"
            "movi %[sh], 15\n"
            "ee.srcmb.s16.qacc q0, %[sh], 0\n"
            "addi %[k], %[k], -4\n"
            "addi %[n], %[n], 1\n"
            "addi %[s], %[s], 1\n"
            "addi %[prev], %[prev], 1\n"
            "ee.vmax.s16 q0, q0, q4\n"
            "addi %[blocks], %[blocks], -1\n"
            "ee.vst.128.ip q0, %[out], 16\n"
            "bnez %[blocks], 1b\n"
            : [n] "+r"(at.above), [s] "+r"(at.below), [w] "+r"(west),
              [prev] "+r"(at.next), [out] "+r"(out), [k] "+r"(kp),
              [blocks] "+r"(blocks), [sh] "=&r"(shift)
            : [p17] "r"(17), [p15] "r"(15), [m13] "r"(-13), [m3] "r"(-3)
            : "memory");
    }

    // With lap = nw + ne + sw + se + 4(n + s + w + e) - 20c, |lap| < 2^21:
    //   lap = 64 * L + l, 0 <= l < 64
    //   T6  = (courant * lap) >> 15
    //       = (courant * L + ((courant * l) >> 6)) >> 9
    // T = T6 / 6 truncated toward zero = floor((T6 + (lap < 0 ? 5 : 0)) / 6).
    // Take h = (courant * L) >> 16, so that T6 - 128h is in [0, 159], and
    // split off a multiple of 6:
    //   T = 21h + floor(g / 6),  g = T6 - 126h + (lap < 0 ? 5 : 0)
    // |h| <= 5120, so g + 12288 is in [2048, 22692], where
    // (x * 10923) >> 16 == x / 6 exactly. The offset adds 2048.
    FL_NO_INLINE static void ninePoint(const WaveRow2D& row, Cursor at,
                                       fl::size blocks,
                                       i16* out) FL_NO_EXCEPT {
        // Read through one moving pointer. `save` must start 16-byte aligned:
        // it holds QACC, because extracting L shifts the low bits out.
        struct FL_ALIGNAS(16) Constants {
            i16 once[4];
            i16 pad[3];
            i16 minus20;
            i16 save[20];
            i16 rest[9];
        } k = {{1, 4, row.dampDecayQ15, 0},
               {0, 0, 0},
               -20,
               {0},
               {-64, row.courantSqQ15, -5, -126, 12288, 10923, -2048,
                static_cast<i16>(0u - static_cast<u32>(row.dampDecayQ15)), row.floorQ15}};
        const i16* kp = k.once;
        const i16* north_west = at.above - 1;
        const i16* west = at.curr - 1;
        const i16* south_west = at.below - 1;
        i32 shift;
        asm volatile(
            "ee.vldbc.16.ip q7, %[k], 2\n"   // 1
            "ee.vldbc.16.ip q6, %[k], 2\n"   // 4
            "ee.vldbc.16.ip q5, %[k], 10\n"  // decay
            "1:\n"
            // QACC = lap; q3 = c.
            "ee.zero.qacc\n"
            "ee.ld.128.usar.xp q0, %[n], %[p17]\n"
            "ee.vld.128.xp q1, %[n], %[m13]\n"
            "ee.src.q q2, q0, q1\n"
            "ee.srci.2q q1, q0, 1\n"
            "ee.src.q q4, q0, q1\n"
            "ee.ld.128.usar.xp q0, %[n], %[p15]\n"
            "ee.vmulas.s16.qacc.ld.xp q1, %[n], %[m3], q2, q7\n"
            "ee.src.q q0, q0, q1\n"
            "ee.vmulas.s16.qacc q4, q6\n"
            "ee.ld.128.usar.xp q2, %[s], %[p17]\n"
            "ee.vmulas.s16.qacc.ld.xp q1, %[s], %[m13], q0, q7\n"
            "ee.src.q q0, q2, q1\n"
            "ee.srci.2q q1, q2, 1\n"
            "ee.src.q q4, q2, q1\n"
            "ee.ld.128.usar.xp q2, %[s], %[p15]\n"
            "ee.vmulas.s16.qacc.ld.xp q1, %[s], %[m3], q0, q7\n"
            "ee.src.q q2, q2, q1\n"
            "ee.vmulas.s16.qacc q4, q6\n"
            "ee.ld.128.usar.xp q0, %[w], %[p17]\n"
            "ee.vmulas.s16.qacc.ld.xp q1, %[w], %[m13], q2, q7\n"
            "ee.src.q q2, q0, q1\n"
            "ee.srci.2q q1, q0, 1\n"
            "ee.src.q q3, q0, q1\n"
            "ee.ld.128.usar.xp q0, %[w], %[p15]\n"
            "ee.vmulas.s16.qacc.ld.xp q1, %[w], %[m3], q2, q6\n"
            "ee.src.q q0, q0, q1\n"
            "ee.vldbc.16.ip q2, %[k], 2\n"  // -20
            "ee.vmulas.s16.qacc q0, q6\n"
            "ee.vmulas.s16.qacc q3, q2\n"
            // q0 = L, q1 = l.
            "ee.st.qacc_l.l.128.ip %[k], 16\n"
            "ee.st.qacc_h.l.128.ip %[k], 16\n"
            "ee.st.qacc_l.h.32.ip %[k], 4\n"
            "ee.st.qacc_h.h.32.ip %[k], -36\n"
            "movi %[sh], 6\n"
            "ee.srcmb.s16.qacc q0, %[sh], 0\n"
            "ee.ld.qacc_l.l.128.ip %[k], 16\n"
            "ee.ld.qacc_h.l.128.ip %[k], 16\n"
            "ee.ld.qacc_l.h.32.ip %[k], 4\n"
            "ee.ld.qacc_h.h.32.ip %[k], 4\n"
            "ee.vldbc.16.ip q2, %[k], 2\n"  // -64
            "movi %[sh], 0\n"
            "ee.vmulas.s16.qacc q0, q2\n"
            "ee.srcmb.s16.qacc q1, %[sh], 0\n"
            // QACC = T6; q4 = h.
            "ee.vldbc.16.ip q2, %[k], 2\n"  // courant
            "ssai 6\n"
            "ee.vmul.s16 q1, q1, q2\n"
            "ssai 16\n"
            "ee.vmul.s16 q4, q0, q2\n"
            "ee.zero.qacc\n"
            "ee.vmulas.s16.qacc q0, q2\n"
            "ee.vmulas.s16.qacc q1, q7\n"
            "movi %[sh], 9\n"
            "ee.srcmb.s16.qacc q1, %[sh], 0\n"
            // q0 = floor(g / 6) + 2048.
            "ee.zero.q q1\n"
            "ee.vcmp.lt.s16 q1, q0, q1\n"  // -1 where lap < 0
            "ee.vldbc.16.ip q2, %[k], 2\n"  // -5
            "ee.vmulas.s16.qacc q1, q2\n"
            "ee.vldbc.16.ip q2, %[k], 2\n"  // -126
            "ee.vmulas.s16.qacc q4, q2\n"
            "ee.vldbc.16.ip q2, %[k], 2\n"  // 12288
            "ee.vmulas.s16.qacc q2, q7\n"
            "movi %[sh], 0\n"
            "ee.srcmb.s16.qacc q0, %[sh], 0\n"
            "ee.vldbc.16.ip q2, %[k], 2\n"  // 10923
            "ee.vmul.s16 q0, q0, q2\n"
            // T = 3 * q1 + q0, with q1 = 6h and q0 = 3h + floor(g / 6).
            "ee.vadds.s16 q1, q4, q4\n"
            "ee.vadds.s16 q1, q1, q4\n"
            "ee.vldbc.16.ip q2, %[k], 2\n"  // -2048
            "ee.vadds.s16 q0, q0, q1\n"
            "ee.vadds.s16 q1, q1, q1\n"
            "ee.vadds.s16 q0, q0, q2\n"
            // Damping, saturation and floor.
            "ee.zero.qacc\n"
            "ee.vmulas.s16.qacc q1, q5\n"
            "ee.vmulas.s16.qacc q1, q5\n"
            "ee.vmulas.s16.qacc q1, q5\n"
            "ee.vmulas.s16.qacc q0, q5\n"
            "ee.ld.128.usar.xp q0, %[prev], %[p15]\n"
            "ee.vmulas.s16.qacc.ld.ip q1, %[prev], 0, q3, q5\n"
            "ee.vmulas.s16.qacc q3, q5\n"
            "ee.src.q q0, q0, q1\n"
            "ee.vldbc.16.ip q2, %[k], 2\n"  // -decay
            "ee.vldbc.16.ip q4, %[k], 0\n"  // floor
            "ee.vmulas.s16.qacc q0, q2\n"
            "movi %[sh], 15\n"
            "ee.srcmb.s16.qacc q0, %[sh], 0\n"
            "addi %[k], %[k], -58\n"
            "addi %[prev], %[prev], 1\n"
            "ee.vmax.s16 q0, q0, q4\n"
            "addi %[blocks], %[blocks], -1\n"
            "ee.vst.128.ip q0, %[out], 16\n"
            "bnez %[blocks], 1b\n"
            : [n] "+r"(north_west), [s] "+r"(south_west), [w] "+r"(west),
              [prev] "+r"(at.next), [out] "+r"(out), [k] "+r"(kp),
              [blocks] "+r"(blocks), [sh] "=&r"(shift)
            : [p17] "r"(17), [p15] "r"(15), [m13] "r"(-13), [m3] "r"(-3)
            : "memory");
    }
};

}  // namespace wave_detail
}  // namespace fl

#endif  // FL_IS_ESP_32S3 && __XTENSA__ && GCC
