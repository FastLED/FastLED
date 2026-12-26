// g++ --std=c++11 test.cpp



#include "fl/math/line_simplification.h"
#include "fl/stl/new.h"
#include "test.h"
#include "fl/math/geometry.h"
#include "fl/math/math.h"
#include "fl/stl/malloc.h"
#include "fl/stl/span.h"
#include "fl/stl/move.h"

FL_TEST_FILE(FL_FILEPATH) {


FL_TEST_CASE("Test Line Simplification") {
    // default‐constructed bitset is empty
    fl::LineSimplifier<float> ls;
    ls.setMinimumDistance(0.1f);
    fl::vector<fl::vec2<float>> points;
    points.push_back({0.0f, 0.0f});
    points.push_back({1.0f, 1.0f});
    points.push_back({2.0f, 2.0f});
    points.push_back({3.0f, 3.0f});
    points.push_back({4.0f, 4.0f});
    ls.simplifyInplace(&points);
    FL_REQUIRE_EQ(2,
               points.size()); // Only 2 points on co-linear line should remain.
    FL_REQUIRE_EQ(fl::vec2<float>(0.0f, 0.0f), points[0]);
    FL_REQUIRE_EQ(fl::vec2<float>(4.0f, 4.0f), points[1]);
}

FL_TEST_CASE("Test simple triangle") {
    fl::LineSimplifier<float> ls;

    fl::vector<fl::vec2<float>> points;
    points.push_back({0.0f, 0.0f}); // First point of triangle
    points.push_back({0.5f, 0.5f});
    points.push_back({0.0f, 1.0f});
    float exceeds_thresh = 0.49f;
    float under_thresh = 0.51f;
    ls.setMinimumDistance(exceeds_thresh);
    fl::vector<fl::vec2<float>> output;
    ls.simplify(points, &output);
    FL_REQUIRE_EQ(3, output.size());
    FL_REQUIRE_EQ(fl::vec2<float>(0.0f, 0.0f), output[0]);
    FL_REQUIRE_EQ(fl::vec2<float>(0.5f, 0.5f), output[1]);
    FL_REQUIRE_EQ(fl::vec2<float>(0.0f, 1.0f), output[2]);

    ls.setMinimumDistance(under_thresh);
    ls.simplify(points, &output);
    FL_REQUIRE_EQ(2, output.size());
    FL_REQUIRE_EQ(fl::vec2<float>(0.0f, 0.0f), output[0]);
    FL_REQUIRE_EQ(fl::vec2<float>(0.0f, 1.0f), output[1]);
}

FL_TEST_CASE("Test Line Simplification with Different Distance Thresholds") {
    fl::LineSimplifier<float> ls;

    // Test with a triangle shape - non-collinear points
    ls.setMinimumDistance(0.5f);
    fl::vector<fl::vec2<float>> points1;
    points1.push_back({0.0f, 0.0f}); // First point of triangle
    points1.push_back({0.3f, 0.3f}); // Should be filtered out (distance < 0.5)
    points1.push_back({1.0f, 1.0f}); // Second point of triangle
    points1.push_back({0.8f, 1.2f}); // Should be filtered out (distance < 0.5)
    points1.push_back({0.0f, 2.0f}); // Third point of triangle
    ls.simplifyInplace(&points1);
    FL_REQUIRE_EQ(3, points1.size()); // Triangle vertices should remain
    FL_REQUIRE_EQ(fl::vec2<float>(0.0f, 0.0f), points1[0]);
    FL_REQUIRE_EQ(fl::vec2<float>(1.0f, 1.0f), points1[1]);
    FL_REQUIRE_EQ(fl::vec2<float>(0.0f, 2.0f), points1[2]);
}

FL_TEST_CASE("Test Line Simplification with Complex Shape") {
    // FL_SUBCASE("at threshold") {
    //     fl::LineSimplifier<float> ls;
    //     // Test with a more complex shape and smaller threshold
    //     ls.setMinimumDistance(0.1f);
    //     fl::vector<vec2<float>> points2;
    //     points2.push_back({0.0f, 0.0f}); // Start point
    //     points2.push_back({0.1f, 0.20f}); // Filtered out
    //     points2.push_back({0.0f, 0.29f}); // Filtered out
    //     points2.push_back({0.0f, 1.0f}); // Should be kept (distance > 0.2)
    //     ls.simplifyInplace(&points2);
    //     FL_REQUIRE_EQ(3, points2.size());
    //     FL_REQUIRE_EQ(vec2<float>(0.0f, 0.0f), points2[0]);
    //     FL_REQUIRE_EQ(vec2<float>(0.10f, 0.10f), points2[1]);
    //     FL_REQUIRE_EQ(vec2<float>(0.0f, 1.0f), points2[2]);
    // };

    FL_SUBCASE("Above threshold") {
        fl::LineSimplifier<float> ls;
        // Test with a more complex shape and larger threshold
        ls.setMinimumDistance(0.101f);
        fl::vector<fl::vec2<float>> points3;
        points3.push_back({0.0f, 0.0f}); // Start point
        points3.push_back({0.1f, 0.1f}); // Filtered out
        points3.push_back({0.0f, 0.3f}); // Filtered out
        points3.push_back({0.0f, 1.0f}); // Should be kept (distance > 0.5)
        ls.simplifyInplace(&points3);
        FL_REQUIRE_EQ(2, points3.size());
        FL_REQUIRE_EQ(fl::vec2<float>(0.0f, 0.0f), points3[0]);
        FL_REQUIRE_EQ(fl::vec2<float>(0.0f, 1.0f), points3[1]);
    };
}

FL_TEST_CASE("Iteratively find the closest point") {
    fl::LineSimplifier<float> ls;
    fl::vector<fl::vec2<float>> points;
    points.push_back({0.0f, 0.0f}); // First point of triangle
    points.push_back({0.5f, 0.5f});
    points.push_back({0.0f, 1.0f});

    float thresh = 0.0;
    while (true) {
        ls.setMinimumDistance(thresh);
        fl::vector<fl::vec2<float>> output;
        ls.simplify(points, &output);
        if (output.size() == 2) {
            break;
        }
        thresh += 0.01f;
    }
    FL_REQUIRE(fl::almost_equal(thresh, 0.5f, 0.01f));
}



FL_TEST_CASE("Binary search the the threshold that gives 3 points") {
    fl::LineSimplifierExact<float> ls;
    fl::vector<fl::vec2<float>> points;
    points.push_back({0.0f, 0.0f}); // First point of triangle
    points.push_back({0.5f, 0.5f});
    points.push_back({0.0f, 1.0f});
    points.push_back({0.6f, 2.0f});
    points.push_back({0.0f, 6.0f});

    ls.setCount(3);

    fl::vector<fl::vec2<float>> out;

    ls.simplify(points, &out);
    FL_REQUIRE_EQ(3, out.size());
    FL_MESSAGE("Done");
}


FL_TEST_CASE("Known bad") {
    fl::vector<fl::vec2<float>> points;
    points.push_back({-3136.439941f, 2546.339844f});
    points.push_back({4580.994141f, -3516.982422f});
    points.push_back({-1228.554688f, -5104.814453f});
    points.push_back({-8806.442383f, 3895.103516f});
    points.push_back({-2039.114746f, 1878.047852f});

    fl::LineSimplifierExact<float> ls;
    ls.setCount(3);
    fl::vector<fl::vec2<float>> out;
    ls.simplify(points, &out);

    FL_MESSAGE("Output points: " << out.size());
    FL_MESSAGE("Output points: " << out);

    FL_REQUIRE_EQ(3, out.size());
}


// FL_TEST_CASE("Binary search reduction to 3 points from 5 random points (1000 runs)") {
//     constexpr int kTrials = 1000;
//     constexpr int kInputPoints = 5;
//     constexpr int kTargetPoints = 3;

//     std::mt19937 rng(123); // fixed seed for reproducibility
//     std::uniform_real_distribution<float> dist(-10000.0f, 10000.0f);

//     for (int trial = 0; trial < kTrials; ++trial) {
//         fl::LineSimplifierExact<float> ls;
//         fl::vector<fl::vec2<float>> points;

//         for (int i = 0; i < kInputPoints; ++i) {
//             points.push_back({dist(rng), dist(rng)});
//         }

//         ls.setCount(kTargetPoints);

//         fl::vector<fl::vec2<float>> out;
//         ls.simplify(points, &out);


//         const bool bad_value = (out.size() != kTargetPoints);

//         if (bad_value) {
//             INFO("Trial " << trial << ": Input points: " << points.size()
//                 << ", Output points: " << out.size() << ", " << out);

//             for (size_t i = 0; i < points.size(); ++i) {
//                 auto p = points[i];
//                 FL_WARN("Input point " << i << ": " << p);
//             }

//             // Assert
//             FL_REQUIRE_EQ(kTargetPoints, out.size());
//         }



//     }

//     MESSAGE("Completed 1000 trials of random 5→3 simplification");
// }

namespace {
int gLineMallocBudget = 0;
bool gLineMallocRefused = false;
bool gLineMallocOnlyOne = false;
bool allowLineMalloc(size_t) FL_NO_EXCEPT {
    if (gLineMallocBudget > 0) {
        --gLineMallocBudget;
        return true;
    }
    gLineMallocRefused = true;
    if (gLineMallocOnlyOne) gLineMallocBudget = 1000000;
    return false;
}

// 300 points need a 38 byte bitset; everything else here is larger.
bool refuseKeepBits(size_t size) FL_NO_EXCEPT { return size != 38; }

fl::vector<fl::vec2<float>> straightLine(int n) {
    fl::vector<fl::vec2<float>> points;
    for (int i = 0; i < n; ++i) {
        points.push_back({static_cast<float>(i), static_cast<float>(i)});
    }
    return points;
}
} // namespace

FL_TEST_CASE("a line in place is simplified or unchanged when memory runs out #5881") {
    // 1 and 40 points fit into the inline bits, 300 do not.
    for (int n : {1, 40, 300, -1, -40, -300}) {
        // Refuse one allocation alone, or with all later ones.
        gLineMallocOnlyOne = n < 0;
        n = n < 0 ? -n : n;
        const fl::vector<fl::vec2<float>> original = straightLine(n);
        int budget = 0;
        for (bool refused = true; refused; ++budget) {
            FL_REQUIRE_LT(budget, 100);
            fl::LineSimplifier<float> ls;
            ls.setMinimumDistance(0.1f);
            fl::vector<fl::vec2<float>> points = original;
            gLineMallocBudget = budget;
            gLineMallocRefused = false;
            fl::libc_impl::set_malloc_hook(allowLineMalloc);
            ls.simplifyInplace(&points);
            fl::libc_impl::set_malloc_hook(nullptr);
            refused = gLineMallocRefused;
            if (refused) {
                FL_CHECK((points == original || points.size() == 2u));
            } else {
                FL_CHECK_EQ(points.size(), n == 1 ? 1u : 2u);
            }
        }
    }
}

FL_TEST_CASE("a refused split stack spill preserves the original line #5881") {
    fl::LineSimplifier<float> ls(0.1f);
    // Warm the output workspace so the only growth is the split stack.
    auto warmup = straightLine(180);
    ls.simplifyInplace(&warmup);
    fl::vector<fl::vec2<float>> points;
    for (int i = 0; i < 150; ++i) {
        // Each split leaves the short left segment pending on the stack.
        points.push_back({static_cast<float>(i), static_cast<float>(i % 2)});
        if (i == 10) points.push_back({10.5f, 0.5f});
    }
    const auto original = points;
    gLineMallocOnlyOne = true;
    gLineMallocBudget = 0;
    gLineMallocRefused = false;
    fl::libc_impl::set_malloc_hook(allowLineMalloc);
    ls.simplifyInplace(&points);
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_REQUIRE(gLineMallocRefused);
    FL_CHECK(points == original);
    ls.simplifyInplace(&points);
    FL_CHECK_EQ(points.size(), 150u);
}

FL_TEST_CASE("a refused survivor buffer preserves the original line #5881") {
    fl::LineSimplifier<float> ls(0.1f);
    auto points = straightLine(40);
    const auto original = points;
    gLineMallocOnlyOne = true;
    gLineMallocBudget = 0;
    gLineMallocRefused = false;
    fl::libc_impl::set_malloc_hook(allowLineMalloc);
    ls.simplifyInplace(&points);
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_REQUIRE(gLineMallocRefused);
    FL_CHECK(points == original);
}

FL_TEST_CASE("a line never partially overwrites a separate output on OOM #5881") {
    const auto points = straightLine(300);
    auto previous = straightLine(1);
    previous[0].x = -1.0f;
    for (bool only_one : {false, true}) {
        fl::LineSimplifier<float> ls(0.1f);
        auto output = previous;
        gLineMallocOnlyOne = only_one;
        gLineMallocBudget = 0;
        gLineMallocRefused = false;
        fl::libc_impl::set_malloc_hook(allowLineMalloc);
        ls.simplify(points, &output);
        fl::libc_impl::set_malloc_hook(nullptr);
        FL_REQUIRE(gLineMallocRefused);
        FL_CHECK(output == (only_one ? points : previous));
    }
}

FL_TEST_CASE("a line keeps all its points when it cannot mark them #5881") {
    fl::LineSimplifier<float> ls;
    ls.setMinimumDistance(0.1f);
    const fl::vector<fl::vec2<float>> points = straightLine(300);
    fl::vector<fl::vec2<float>> output;
    fl::libc_impl::set_malloc_hook(refuseKeepBits);
    ls.simplify(points, &output);
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_CHECK(output == points);
    ls.simplify(points, &output);
    FL_CHECK_EQ(output.size(), 2u);
}

} // FL_TEST_FILE
