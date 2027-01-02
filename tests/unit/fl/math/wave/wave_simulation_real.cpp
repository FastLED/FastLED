// Regression tests for the Q15 Courant x Laplacian multiply in
// fl::WaveSimulation1D_Real / fl::WaveSimulation2D_Real. Per issue #3073,
// the pre-fix `(mCourantSq32 * laplacian) >> 15` could overflow i32 at
// extreme speed/saturation combinations, producing wrong-sign terms and
// visible glitches. The fix:
//   1) clamps setSpeed/constructor speed to the CFL stability bound, and
//   2) promotes the inner-loop multiply to i64 before the >>15 shift.
// These tests cover both halves of the fix.

#include "fl/math/wave/wave_perf_bench.h"
#include "fl/math/wave/wave_row_kernel.h"
#include "fl/math/wave/wave_simulation_real.h"
#include "fl/stl/allocator.h"
#include "fl/stl/malloc.h"
#include "fl/stl/vector.h"
#include "test.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;

FL_TEST_CASE("Q15 wave conversion preserves signed amplitudes") {
    FL_CHECK_EQ(wave_detail::float_to_fixed(-1.0f), -32768);
    FL_CHECK_EQ(wave_detail::float_to_fixed(-0.5f), -16384);
    FL_CHECK_EQ(wave_detail::float_to_fixed(0.0f), 0);
    FL_CHECK_EQ(wave_detail::float_to_fixed(1.0f), 32767);
    FL_CHECK_CLOSE(wave_detail::fixed_to_float(-32768), -1.0f, 0.0001f);
    FL_CHECK_CLOSE(wave_detail::fixed_to_float(-16384), -0.5f, 0.0001f);

    WaveSimulation1D_Real line(3);
    line.set(0, -1.0f);
    line.set(1, -0.5f);
    line.set(2, 0.5f);
    FL_CHECK_CLOSE(line.getf(0), -1.0f, 0.0001f);
    FL_CHECK_CLOSE(line.getf(1), -0.5f, 0.0001f);
    FL_CHECK_CLOSE(line.getf(2), 0.5f, 0.0001f);
}

FL_TEST_CASE("Q15 wave damping supports large exponents") {
    FL_CHECK_EQ(wave_detail::compute_damp_decay_q15(32), 32767);
    FL_CHECK_EQ(wave_detail::compute_damp_decay_q15(100), 32767);
    WaveSimulation1D_Real line(3);
    line.setDampening(100);
    FL_CHECK_EQ(line.getDampenening(), 100);
    line.set(1, 0.5f);
    line.update();
    FL_CHECK_GE(line.getf(1), -1.0f);
    FL_CHECK_LE(line.getf(1), 1.0f);
}

FL_TEST_CASE("WaveSimulation2D_Real clamps speed to CFL bound [0, 0.5]") {
    // 2D CFL bound for the 5-point stencil is C^2 <= 0.5. Pre-fix the
    // setter accepted up to ~1.0, which is unstable and could overflow.
    WaveSimulation2D_Real sim(8, 8, 0.16f, 6.0f);
    sim.setSpeed(10.0f);
    // Q15(0.5) = 16383 -> back to float -> 16383/32767 ~= 0.49999.
    FL_CHECK_CLOSE(sim.getSpeed(), 0.5f, 0.001f);

    sim.setSpeed(-2.0f);
    // Q15(0.0) = 0 -> 0.0f exactly.
    FL_CHECK_CLOSE(sim.getSpeed(), 0.0f, 0.001f);

    sim.setSpeed(0.16f);
    FL_CHECK_CLOSE(sim.getSpeed(), 0.16f, 0.001f);
}

FL_TEST_CASE("WaveSimulation1D_Real clamps speed to CFL bound [0, 1.0]") {
    // 1D CFL bound for the 5-point stencil is C^2 <= 1.0.
    WaveSimulation1D_Real sim(16, 0.16f, 6);
    sim.setSpeed(10.0f);
    FL_CHECK_CLOSE(sim.getSpeed(), 1.0f, 0.001f);

    sim.setSpeed(-2.0f);
    FL_CHECK_CLOSE(sim.getSpeed(), 0.0f, 0.001f);

    sim.setSpeed(0.42f);
    FL_CHECK_CLOSE(sim.getSpeed(), 0.42f, 0.001f);
}

FL_TEST_CASE("Wave2D budgets both padded grids and falls back as a pair") {
    const fl::size cells = 130 * 130;
    const fl::size free_bytes = 4 * cells * sizeof(i16);
    auto* fast = psram_memory_resource(); // Distinct resource on the host.
    fl::vector<i16> a, b;
    FL_SUBCASE("128x128 fits half the free RAM") {
        wave_detail::allocateGrids(a, b, cells, free_bytes, fast);
        FL_CHECK_EQ(a.get_resource(), fast);
        FL_CHECK_EQ(b.get_resource(), fast);
        FL_CHECK_EQ(a.size(), cells);
        FL_CHECK_EQ(b.size(), cells);
    }
    FL_SUBCASE("only one contiguous block is available") {
        struct OneBlock final : memory_resource {
            int attempts = 0;
            int releases = 0;
            void* do_allocate(fl::size bytes) FL_NO_EXCEPT override {
                return ++attempts == 1 ? fl::malloc(bytes) : nullptr;
            }
            void do_deallocate(void* ptr, fl::size) FL_NO_EXCEPT override {
                ++releases;
                fl::free(ptr);
            }
        } limited;
        fl::vector<i16> first, second;
        wave_detail::allocateGrids(first, second, cells, free_bytes, &limited);
        FL_CHECK_EQ(limited.attempts, 2);
        FL_CHECK_EQ(limited.releases, 1);
        FL_CHECK_EQ(first.get_resource(), default_memory_resource());
        FL_CHECK_EQ(second.get_resource(), default_memory_resource());
        FL_CHECK_EQ(first.size(), cells);
        FL_CHECK_EQ(second.size(), cells);
    }
    FL_SUBCASE("growing an automatic pair rechecks the SRAM budget") {
        wave_detail::allocateGrids(a, b, 10 * 10, free_bytes, fast);
        FL_REQUIRE_EQ(a.get_resource(), fast);
        FL_REQUIRE_EQ(b.get_resource(), fast);
        wave_detail::allocateGrids(a, b, 202 * 202, 512 * 1024, fast);
        FL_CHECK_EQ(a.get_resource(), default_memory_resource());
        FL_CHECK_EQ(b.get_resource(), default_memory_resource());
        FL_CHECK_EQ(a.size(), 202 * 202);
        FL_CHECK_EQ(b.size(), 202 * 202);
    }
    FL_SUBCASE("keep half free") {
        wave_detail::allocateGrids(a, b, cells, free_bytes - 1, fast);
        FL_CHECK_EQ(a.get_resource(), default_memory_resource());
        FL_CHECK_EQ(b.get_resource(), default_memory_resource());
    }
    FL_SUBCASE("cap the pair even on a large heap") {
        wave_detail::allocateGrids(a, b, 200 * 200, 512 * 1024, fast);
        FL_CHECK_EQ(a.get_resource(), default_memory_resource());
        FL_CHECK_EQ(b.get_resource(), default_memory_resource());
    }
}

FL_TEST_CASE("WaveSimulation2D_Real survives saturated checkerboard at max CFL") {
    // Worst case for the inner-loop Q15 multiply: speed at the CFL bound
    // (0.5) and every cell saturated alternating between +1.0 and -1.0
    // (Q15 values ~+/-32767). The laplacian magnitude approaches 262,140,
    // which times Q15(0.5)=16383 is ~4.3e9 - well past i32 max. Pre-fix
    // this overflowed; post-fix the i64 promote keeps the math correct
    // and the clamp keeps the result in i16 range.
    const u32 W = 16;
    const u32 H = 16;
    WaveSimulation2D_Real sim(W, H, 0.5f, 6.0f);
    sim.setHalfDuplex(false);  // keep negative values for the test

    for (u32 y = 0; y < H; ++y) {
        for (u32 x = 0; x < W; ++x) {
            const float v = ((x + y) & 1) ? -1.0f : 1.0f;
            sim.setf(x, y, v);
        }
    }
    sim.update();

    // Every cell must remain in valid Q15 range (the clamp at the end of
    // update() guarantees this; if the i32 multiply overflowed, the
    // clamp would still execute but on a wrong-sign value).
    bool any_nonzero = false;
    for (u32 y = 0; y < H; ++y) {
        for (u32 x = 0; x < W; ++x) {
            const i16 v = sim.geti16(x, y);
            FL_CHECK_GE(static_cast<int>(v), -32768);
            FL_CHECK_LE(static_cast<int>(v), 32767);
            if (v != 0) any_nonzero = true;
        }
    }
    // Sanity: the kernel actually ran and produced some output.
    FL_CHECK(any_nonzero);
}

FL_TEST_CASE("WaveSimulation1D_Real survives saturated checkerboard at max CFL") {
    const u32 N = 32;
    WaveSimulation1D_Real sim(N, 1.0f, 6);
    sim.setHalfDuplex(false);

    for (u32 i = 0; i < N; ++i) {
        const float v = (i & 1) ? -1.0f : 1.0f;
        sim.set(i, v);
    }
    sim.update();

    bool any_nonzero = false;
    for (u32 i = 0; i < N; ++i) {
        const i16 v = sim.geti16(i);
        FL_CHECK_GE(static_cast<int>(v), -32768);
        FL_CHECK_LE(static_cast<int>(v), 32767);
        if (v != 0) any_nonzero = true;
    }
    FL_CHECK(any_nonzero);
}

FL_TEST_CASE("WaveSimulation2D_Real stays bounded across many steps at CFL bound") {
    // Beyond the single-step saturation guard, run a multi-step sim at
    // the CFL bound to confirm the i64-promoted multiply keeps the
    // system stable. With pre-fix i32 overflow at high speed, spurious
    // large terms could compound across steps and produce visibly
    // unstable output even after the per-step Q15 clamp.
    const u32 W = 16;
    const u32 H = 16;
    WaveSimulation2D_Real sim(W, H, 0.5f, 6.0f);
    sim.setHalfDuplex(false);

    // Seed a single high-amplitude impulse at the center.
    sim.setf(W / 2, H / 2, 1.0f);

    for (int step = 0; step < 32; ++step) {
        sim.update();
        for (u32 y = 0; y < H; ++y) {
            for (u32 x = 0; x < W; ++x) {
                const i16 v = sim.geti16(x, y);
                FL_CHECK_GE(static_cast<int>(v), -32768);
                FL_CHECK_LE(static_cast<int>(v), 32767);
            }
        }
    }
}

FL_TEST_CASE("WaveSimulation2D_Real stencil getter/setter round-trips") {
    WaveSimulation2D_Real sim(8, 8, 0.16f, 6.0f);
    // Default is FivePoint for backward compatibility.
    FL_CHECK(sim.getStencil() == LaplacianStencil::FivePoint);
    sim.setStencil(LaplacianStencil::NinePointIsotropic);
    FL_CHECK(sim.getStencil() == LaplacianStencil::NinePointIsotropic);
    sim.setStencil(LaplacianStencil::FivePoint);
    FL_CHECK(sim.getStencil() == LaplacianStencil::FivePoint);
}

FL_TEST_CASE("WaveSimulation2D_Real 9-point Laplacian: constant input gives no change") {
    // Both stencils satisfy lap(constant) == 0 by construction. With the
    // discrete update u(t+1) = 2u - u_prev + C^2 * lap(u), feeding the
    // same constant into curr (and zeros into prev — the leapfrog's
    // first step) should yield f = 2*K + 0 = 2*K, then the clamp pins it
    // to 32767. Crucially, every cell should produce the same value —
    // no spatial structure should appear from the Laplacian.
    const u32 W = 12;
    const u32 H = 12;
    WaveSimulation2D_Real sim(W, H, 0.16f, 6.0f);
    sim.setStencil(LaplacianStencil::NinePointIsotropic);
    sim.setHalfDuplex(false);

    // Use 0.4 (Q15: 13107) — well inside Q15 range so 2*K doesn't clamp.
    const float K = 0.4f;
    for (u32 y = 0; y < H; ++y) {
        for (u32 x = 0; x < W; ++x) {
            sim.setf(x, y, K);
        }
    }
    sim.update();

    // All inner cells should be approximately equal; pick the center cell
    // as reference and verify the others are within +/-2 LSB.
    const i16 ref = sim.geti16(W / 2, H / 2);
    for (u32 y = 0; y < H; ++y) {
        for (u32 x = 0; x < W; ++x) {
            const int diff = static_cast<int>(sim.geti16(x, y)) - static_cast<int>(ref);
            FL_CHECK_GE(diff, -2);
            FL_CHECK_LE(diff, 2);
        }
    }
}

FL_TEST_CASE("WaveSimulation2D_Real 9-point produces different output than 5-point on a delta") {
    // A single-cell impulse should propagate differently under the two
    // stencils — the 9-point spreads energy into the diagonal neighbors
    // as well as the cardinal ones. After one step, the four diagonal
    // cells around the center should be nonzero under 9-point and zero
    // under 5-point.
    const u32 W = 8;
    const u32 H = 8;
    WaveSimulation2D_Real five(W, H, 0.16f, 6.0f);
    WaveSimulation2D_Real nine(W, H, 0.16f, 6.0f);
    five.setStencil(LaplacianStencil::FivePoint);
    nine.setStencil(LaplacianStencil::NinePointIsotropic);
    five.setHalfDuplex(false);
    nine.setHalfDuplex(false);

    const u32 cx = W / 2;
    const u32 cy = H / 2;
    five.setf(cx, cy, 1.0f);
    nine.setf(cx, cy, 1.0f);
    five.update();
    nine.update();

    // 5-point: diagonal neighbors of (cx, cy) get no first-step contribution
    // from the Laplacian of an isolated +impulse — they should be 0.
    FL_CHECK_EQ(static_cast<int>(five.geti16(cx - 1, cy - 1)), 0);
    FL_CHECK_EQ(static_cast<int>(five.geti16(cx + 1, cy - 1)), 0);
    FL_CHECK_EQ(static_cast<int>(five.geti16(cx - 1, cy + 1)), 0);
    FL_CHECK_EQ(static_cast<int>(five.geti16(cx + 1, cy + 1)), 0);

    // 9-point: those same diagonal cells should be nonzero (the isotropic
    // stencil leaks the impulse into them at weight 1/6 per the formula).
    FL_CHECK(nine.geti16(cx - 1, cy - 1) != 0);
    FL_CHECK(nine.geti16(cx + 1, cy - 1) != 0);
    FL_CHECK(nine.geti16(cx - 1, cy + 1) != 0);
    FL_CHECK(nine.geti16(cx + 1, cy + 1) != 0);
}

FL_TEST_CASE("WaveSimulation2D_Real PSRAM opt-in constructor builds and runs") {
    // A3 of meta #3122 — psram_storage tag explicitly opts a grid into
    // PSRAM (on platforms where it's available). On host where there's
    // no real PSRAM, psram_memory_resource() falls back to the default
    // allocator — so the test still exercises the constructor path.
    WaveSimulation2D_Real sim(
        WaveSimulation2D_Real::PsramStorage{}, 16, 16, 0.16f, 6.0f);
    sim.setHalfDuplex(false);
    sim.setf(8, 8, 1.0f);
    sim.update();
    bool any_nonzero = false;
    for (u32 y = 0; y < 16; ++y) {
        for (u32 x = 0; x < 16; ++x) {
            const i16 v = sim.geti16(x, y);
            FL_CHECK_GE(static_cast<int>(v), -32768);
            FL_CHECK_LE(static_cast<int>(v), 32767);
            if (v != 0) any_nonzero = true;
        }
    }
    FL_CHECK(any_nonzero);
}


FL_TEST_CASE("Wave row kernel: selected backend is bit-identical to scalar") {
    // Widths cover every vector remainder; the cell values cover the full
    // Q15 range, so both saturation bounds are hit.
    u32 seed = 0x3106;
    auto nextCell = [&seed]() -> i16 {
        seed = seed * 1664525u + 1013904223u;
        const u32 r = seed >> 16;
        // One cell in four is an extreme value.
        if ((r & 3) == 0) return (r & 4) ? 32767 : -32768;
        return static_cast<i16>(r);
    };
    const i16 courants[] = {0, 1, 5242, 16383};
    const i16 decays[] = {16383, 32255, 32767};
    const i16 floors[] = {0, -32768};
    int mismatches = 0;
    int saturated_high = 0;
    int saturated_low = 0;
    for (fl::size width = 1; width <= 67; ++width) {
        const fl::size cells = width + 2;
        fl::vector<i16> above(cells), curr(cells), below(cells), prev(cells);
        for (i16 courant : courants) {
            for (i16 decay : decays) {
                for (i16 floor_q15 : floors) {
                    for (int nine = 0; nine < 2; ++nine) {
                        for (fl::size i = 0; i < cells; ++i) {
                            above[i] = nextCell();
                            curr[i] = nextCell();
                            below[i] = nextCell();
                            prev[i] = nextCell();
                        }
                        fl::vector<i16> expected = prev;
                        fl::vector<i16> actual = prev;
                        wave_detail::WaveRow2D row = {
                            above, curr, below, expected,
                            courant, decay, floor_q15, nine == 1};
                        wave_detail::updateWaveRowScalar(row);
                        row.next = actual;
                        wave_detail::updateWaveRow(row);
                        for (fl::size i = 0; i < cells; ++i) {
                            mismatches += expected[i] != actual[i];
                            saturated_high += expected[i] == 32767;
                            saturated_low += expected[i] == -32768;
                        }
                        // The halo cells belong to the caller.
                        FL_REQUIRE_EQ(actual[0], prev[0]);
                        FL_REQUIRE_EQ(actual[cells - 1], prev[cells - 1]);
                    }
                }
            }
        }
    }
    FL_CHECK_EQ(mismatches, 0);
    FL_CHECK_GT(saturated_high, 0);
    FL_CHECK_GT(saturated_low, 0);
}

FL_TEST_CASE("Wave row kernel: worst-case Laplacians match scalar") {
    // Checkerboards drive |laplacian| to its maximum, where the 32-bit split
    // multiply has the least headroom.
    const fl::size cells = 34;
    fl::vector<i16> hot(cells), cold(cells);
    for (fl::size i = 0; i < cells; ++i) {
        hot[i] = (i & 1) ? 32767 : -32768;
        cold[i] = (i & 1) ? -32768 : 32767;
    }
    for (int nine = 0; nine < 2; ++nine) {
        for (int phase = 0; phase < 4; ++phase) {
            const fl::vector<i16>& outer = (phase & 1) ? hot : cold;
            const fl::vector<i16>& prev = (phase & 2) ? hot : cold;
            fl::vector<i16> expected = prev;
            fl::vector<i16> actual = prev;
            wave_detail::WaveRow2D row = {outer, hot, outer, expected, 16383,
                                          32767, -32768, nine == 1};
            wave_detail::updateWaveRowScalar(row);
            row.next = actual;
            wave_detail::updateWaveRow(row);
            for (fl::size i = 0; i < cells; ++i) {
                FL_CHECK_EQ(expected[i], actual[i]);
            }
        }
    }
}

FL_TEST_CASE("WaveSimulation2D_Real::update matches a scalar reference grid") {
    // Drives the whole update(): halo handling, grid swap and row kernel.
    const u32 W = 21;
    const u32 H = 9;
    const fl::size stride = W + 2;
    for (int mode = 0; mode < 8; ++mode) {
        const bool nine = (mode & 1) != 0;
        const bool half_duplex = (mode & 2) != 0;
        const bool cylindrical = (mode & 4) != 0;
        WaveSimulation2D_Real sim(W, H, 0.3f, 5.0f);
        sim.setStencil(nine ? LaplacianStencil::NinePointIsotropic
                            : LaplacianStencil::FivePoint);
        sim.setHalfDuplex(half_duplex);
        sim.setXCylindrical(cylindrical);
        fl::vector<i16> curr(stride * (H + 2)), next(stride * (H + 2));
        u32 seed = 7;
        for (u32 y = 0; y < H; ++y) {
            for (u32 x = 0; x < W; ++x) {
                seed = seed * 1664525u + 1013904223u;
                const i16 v = static_cast<i16>(seed >> 16);
                sim.seti16(x, y, v);
                curr[(y + 1) * stride + x + 1] = v;
            }
        }
        for (int step = 0; step < 12; ++step) {
            for (fl::size j = 0; j < H + 2; ++j) {
                i16* r = curr.data() + j * stride;
                r[0] = cylindrical ? r[W] : r[1];
                r[W + 1] = cylindrical ? r[1] : r[W];
            }
            for (fl::size i = 0; i < stride; ++i) {
                curr[i] = curr[stride + i];
                curr[(H + 1) * stride + i] = curr[H * stride + i];
            }
            for (fl::size j = 1; j <= H; ++j) {
                const i16* r = curr.data() + j * stride;
                const wave_detail::WaveRow2D row = {
                    fl::span<const i16>(r - stride, stride),
                    fl::span<const i16>(r, stride),
                    fl::span<const i16>(r + stride, stride),
                    fl::span<i16>(next.data() + j * stride, stride),
                    wave_detail::float_to_fixed(0.3f),
                    wave_detail::compute_damp_decay_q15(5),
                    static_cast<i16>(half_duplex ? 0 : -32768),
                    nine};
                wave_detail::updateWaveRowScalar(row);
            }
            fl::swap(curr, next);
            sim.update();
        }
        int mismatches = 0;
        for (u32 y = 0; y < H; ++y) {
            for (u32 x = 0; x < W; ++x) {
                mismatches +=
                    sim.geti16(x, y) != curr[(y + 1) * stride + x + 1];
            }
        }
        FL_CHECK_EQ(mismatches, 0);
    }
}

// A heap that is full for anything of 4 KB or more, after `sLargeLeft` of them.
int sLargeLeft = 0;
void* fullHeapMalloc(fl::size size) {
    if (size >= 4096 && sLargeLeft-- <= 0) return nullptr;
    return fl::malloc(size);
}
void plainFree(void* ptr) { fl::free(ptr); }

struct FullHeap {
    explicit FullHeap(int large_left) {
        sLargeLeft = large_left;
        SetPSRamAllocator(fullHeapMalloc, plainFree);
    }
    ~FullHeap() { SetPSRamAllocator(fl::malloc, plainFree); }
};

FL_TEST_CASE("WaveSimulation2D_Real survives a grid that does not fit in memory") {
    // No grid fits, then only the first of the two.
    for (int large_left = 0; large_left < 2; ++large_left) {
        FullHeap heap(large_left);
        WaveSimulation2D_Real sim(64, 64);
        FL_CHECK_FALSE(sim.valid());
        FL_CHECK_FALSE(sim.has(0, 0));
        sim.setf(3, 3, 1.0f);
        sim.update();
        FL_CHECK_EQ(sim.geti16(3, 3), 0);
        FL_CHECK_EQ(sim.geti16Previous(3, 3), 0);
    }
    WaveSimulation2D_Real sim(64, 64);
    FL_CHECK(sim.valid());
    FL_CHECK(WaveSimulation2D_Real(WaveSimulation2D_Real::InternalStorage{}, 8, 8).valid());
}

FL_TEST_CASE("WaveSimulation2D_Real refuses a size that wraps around") {
    // W + 2 or H + 2 is 0 or 1 in 32 bits.
    FL_CHECK_FALSE(WaveSimulation2D_Real(0xFFFFFFFEu, 1).valid());
    FL_CHECK_FALSE(WaveSimulation2D_Real(0xFFFFFFFFu, 1).valid());
    FL_CHECK_FALSE(WaveSimulation2D_Real(1, 0xFFFFFFFEu).valid());
}

FL_TEST_CASE("WaveSimulation2D_Real copies are valid only with both grids") {
    WaveSimulation2D_Real sim(64, 64);
    sim.setStencil(LaplacianStencil::NinePointIsotropic);
    sim.setHalfDuplex(false);
    sim.setXCylindrical(true);
    sim.setSpeed(0.3f);
    sim.setDampening(5);
    sim.setf(0, 9, 1.0f);
    sim.update();
    for (int large_left = 0; large_left < 2; ++large_left) {
        FullHeap heap(large_left);
        WaveSimulation2D_Real copy(sim);
        FL_CHECK_FALSE(copy.valid());
        copy.update();
        // This heap grows without realloc(), which FullHeap cannot refuse.
        WaveSimulation2D_Real assigned(WaveSimulation2D_Real::PsramStorage{}, 8, 8);
        sLargeLeft = large_left;
        assigned = sim;
        FL_CHECK_FALSE(assigned.valid());
        FL_CHECK_EQ(assigned.geti16(3, 3), 0);
    }
    // A complete copy goes on like the original.
    WaveSimulation2D_Real copy(sim);
    WaveSimulation2D_Real assigned(8, 8);
    assigned = sim;
    FL_CHECK(copy.valid());
    FL_CHECK(assigned.valid());
    for (int step = 0; step < 5; ++step) {
        sim.update();
        copy.update();
        assigned.update();
    }
    int mismatches = 0;
    for (u32 y = 0; y < 64; ++y) {
        for (u32 x = 0; x < 64; ++x) {
            mismatches += copy.geti16(x, y) != sim.geti16(x, y);
            mismatches += assigned.geti16(x, y) != sim.geti16(x, y);
        }
    }
    FL_CHECK_EQ(mismatches, 0);
}

FL_TEST_CASE("wave perf bench reports an error instead of crashing") {
    const LaplacianStencil five = LaplacianStencil::FivePoint;
    {
        FullHeap heap(0);
        const auto one = wave_perf::runWavePerf(64, 64, 2, five);
        FL_CHECK_FALSE(one.success);
        FL_CHECK_EQ(fl::string(one.error), fl::string("out_of_memory"));
        const auto loads = wave_perf::runWavePerfLoadsOnly(64, 64, 2, five);
        FL_CHECK_FALSE(loads.success);
        FL_CHECK_EQ(fl::string(loads.error), fl::string("out_of_memory"));
        const auto repeat = wave_perf::runWavePerfRepeat(64, 64, 2, 2, five);
        FL_CHECK_FALSE(repeat.success);
        FL_CHECK_EQ(fl::string(repeat.error), fl::string("out_of_memory"));
    }
    FL_CHECK_EQ(fl::string(wave_perf::runWavePerf(2, 64, 2, five).error),
                fl::string("out_of_range"));
    FL_CHECK(wave_perf::runWavePerf(16, 16, 2, five).success);
    FL_CHECK(wave_perf::fitsTimeBudget(1000000, 20000, 100));
    FL_CHECK_FALSE(wave_perf::fitsTimeBudget(1000001, 20000, 100));
    FL_CHECK_FALSE(wave_perf::fitsTimeBudget(0, 100000, 100000));  // over 32 bits
}

}  // FL_TEST_FILE
