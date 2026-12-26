// WaveFx reads the wave grid row by row (#3113). Its output must be the same as
// with one WaveSimulation2D::getu8() call per pixel.

#include "fl/fx/2d/wave.h"
#include "fl/gfx/colorutils.h"
#include "fl/math/wave/wave_simulation.h"
#include "fl/math/xymap.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/vector.h"
#include "test.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;

namespace {

// The per-pixel mapping that the row reader replaced.
class CellwiseMap : public WaveCrgbMap {
  public:
    explicit CellwiseMap(const GradientInlined *gradient) : mGradient(gradient) {}
    void mapWaveToLEDs(const XYMap &xymap, WaveSimulation2D &sim,
                       fl::span<CRGB> leds) FL_NO_EXCEPT override {
        for (u32 y = 0; y < sim.getHeight(); ++y) {
            for (u32 x = 0; x < sim.getWidth(); ++x) {
                const u8 v = sim.getu8(x, y);
                leds[xymap(x, y)] =
                    mGradient ? mGradient->colorAt(v) : CRGB(v, v, v);
            }
        }
    }

  private:
    const GradientInlined *mGradient;
};

struct Size {
    u16 w, h;
};

// 1, one block, one block and a rest, odd sizes, more than a u8 of cells.
const Size kSizes[] = {{1, 1}, {7, 5}, {31, 3}, {32, 2}, {33, 17}, {65, 9}, {257, 3}};
const SuperSample kFactors[] = {
    SuperSample::SUPER_SAMPLE_NONE, SuperSample::SUPER_SAMPLE_2X,
    SuperSample::SUPER_SAMPLE_4X, SuperSample::SUPER_SAMPLE_8X};

}  // namespace

FL_TEST_CASE("WaveSimulation2D::getu8Row matches getu8 for every cell") {
    for (const Size &size : kSizes) {
        for (SuperSample factor : kFactors) {
            for (int mode = 0; mode < 4; ++mode) {
                WaveSimulation2D sim(size.w, size.h, factor, 0.25f, 9.0f);
                sim.setHalfDuplex((mode & 1) != 0);
                sim.setEasingMode((mode & 2)
                                      ? U8EasingFunction::WAVE_U8_MODE_SQRT
                                      : U8EasingFunction::WAVE_U8_MODE_LINEAR);
                sim.setf(size.w / 2, size.h / 2, 1.0f);
                u32 seed = 1;
                for (int step = 0; step < 3; ++step) {
                    // Distinct cells inside a block, of both signs.
                    for (u32 y = 0; y < sim.real().getHeight(); ++y) {
                        for (u32 x = 0; x < sim.real().getWidth(); ++x) {
                            seed = seed * 1664525u + 1013904223u;
                            sim.real().seti16(x, y, static_cast<i16>(seed >> 16));
                        }
                    }
                    for (int updates = 0; updates < step; ++updates) {
                        sim.update();
                    }
                    int wrong = 0;
                    for (u32 y = 0; y <= size.h; ++y) {
                        for (u32 x = 0; x <= size.w; x += 5) {
                            // Two cells past the edge: same as getu8() there.
                            fl::vector<u8> row(size.w - x + 2);
                            for (int cut = 0; cut <= 2; cut += 2) {
                                fl::span<u8> out(row.data(), row.size() - cut);
                                sim.getu8Row(x, y, out);
                                for (fl::size i = 0; i < out.size(); ++i) {
                                    wrong += out[i] != sim.getu8(x + i, y);
                                }
                            }
                        }
                    }
                    FL_CHECK_EQ(wrong, 0);
                }
            }
        }
    }
}

FL_TEST_CASE("WaveSimulation2D::getu8Row reads a replaced smaller grid like getu8") {
    WaveSimulation2D sim(3, 3);
    sim.real() = WaveSimulation2D_Real(2, 1);
    sim.setf(1, 0, 1.0f);
    for (u32 y = 0; y < 3; ++y) {
        u8 row[3] = {1, 1, 1};
        sim.getu8Row(0, y, row);
        for (u32 x = 0; x < 3; ++x) {
            FL_CHECK_EQ(row[x], sim.getu8(x, y));
            FL_CHECK_EQ(row[x] != 0, x == 1 && y == 0);
        }
    }
}

FL_TEST_CASE("WaveSimulation2D::getu8Row survives a wrapped grid size") {
    // 0x80000001 * 2 wraps to a backing grid that is two cells wide.
    WaveSimulation2D sim(0x80000001u, 1, SuperSample::SUPER_SAMPLE_2X);
    FL_REQUIRE_EQ(sim.real().getWidth(), 2u);
    u8 cell[1] = {1};
    sim.getu8Row(0x80000000u, 0, cell);
    FL_CHECK_EQ(cell[0], sim.getu8(0x80000000u, 0));
}

FL_TEST_CASE("WaveSimulation2D::getu8Row matches getu8 without a usable grid") {
    struct Case {
        u32 w, h;
        int factor;
    };
    // No cells, a grid too large to allocate, and factors without a row path.
    const Case cases[] = {{0, 0, 1}, {0, 3, 2}, {3, 0, 2}, {0xfffffffeu, 1, 1},
                          {3, 3, 0}, {3, 3, 3}};
    for (const Case &c : cases) {
        WaveSimulation2D sim(c.w, c.h, static_cast<SuperSample>(c.factor));
        sim.setf(1, 1, 1.0f);
        for (u32 y = 0; y < 3; ++y) {
            sim.getu8Row(0, y, fl::span<u8>());
            u8 row[3] = {1, 1, 1};
            sim.getu8Row(0, y, row);
            for (u32 x = 0; x < 3; ++x) {
                FL_CHECK_EQ(row[x], sim.getu8(x, y));
            }
        }
    }
}

FL_TEST_CASE("WaveFx output is identical to per-pixel reads") {
    const CRGBPalette16 palette(CRGB::Black, CRGB::Blue, CRGB::Aqua, CRGB::White);
    const GradientInlined gradient(palette);
    for (const Size &size : kSizes) {
        for (int bits = 0; bits < 64; ++bits) {
            WaveFxArgs args;
            args.factor = (bits & 1) ? SuperSample::SUPER_SAMPLE_2X
                                     : SuperSample::SUPER_SAMPLE_NONE;
            args.output_blur_amount = (bits & 2) ? 96 : 0;
            args.half_duplex = (bits & 4) != 0;
            const bool use_gradient = (bits & 8) != 0;
            args.use_change_grid = (bits & 16) != 0;
            const XYMap map = (bits & 32)
                                  ? XYMap::constructSerpentine(size.w, size.h)
                                  : XYMap::constructRectangularGrid(size.w, size.h);
            WaveFxArgs cell_args = args;
            if (use_gradient) {
                args.crgbMap = fl::make_shared<WaveCrgbGradientMap>(palette);
            }
            cell_args.crgbMap =
                fl::make_shared<CellwiseMap>(use_gradient ? &gradient : nullptr);
            WaveFx fx(map, args);
            WaveFx reference(map, cell_args);
            fx.setHalfDuplex(args.half_duplex);
            reference.setHalfDuplex(args.half_duplex);
            fl::vector<CRGB> leds(size.w * size.h);
            fl::vector<CRGB> expected(size.w * size.h);
            int wrong = 0;
            int lit = 0;
            for (int frame = 0; frame < 12; ++frame) {
                if (frame % 5 == 0) {
                    const u32 x = (frame * 3 + 1) % size.w;
                    const u32 y = (frame + 1) % size.h;
                    fx.setf(x, y, 1.0f);
                    reference.setf(x, y, 1.0f);
                }
                fx.draw(Fx::DrawContext(frame * 16, leds));
                reference.draw(Fx::DrawContext(frame * 16, expected));
                for (fl::size i = 0; i < leds.size(); ++i) {
                    wrong += leds[i] != expected[i];
                    lit += expected[i] != CRGB(0, 0, 0);
                }
            }
            FL_CHECK_EQ(wrong, 0);
            FL_CHECK_GT(lit, 0);
        }
    }
}

}
