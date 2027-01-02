// Audio detector tests — lightweight detectors (backbeat, downbeat, dynamics, energy, frequency bands, percussion, tempo)
// ok cpp include
#include "test.h"
#include "tests/unit/fl/audio/detector/backbeat.hpp"
#include "tests/unit/fl/audio/detector/downbeat.hpp"
#include "tests/unit/fl/audio/detector/dynamics_analyzer.hpp"
#include "tests/unit/fl/audio/detector/drop.hpp"
#include "tests/unit/fl/audio/detector/energy_analyzer.hpp"
#include "tests/unit/fl/audio/detector/frequency_bands.hpp"
#include "tests/unit/fl/audio/detector/percussion.hpp"
#include "tests/unit/fl/audio/detector/tempo_analyzer.hpp"
#include "test_malloc_budget.h"
#include "fl/audio/detector/chord.h"

FL_TEST_CASE("ChordDetector rebuilds a template map that was refused #5941") {
    // C major: C4, E4 and G4.
    fl::vector<fl::i16> pcm(512);
    for (int i = 0; i < 512; ++i) {
        const float t = static_cast<float>(i) / 44100.0f;
        pcm[i] = static_cast<fl::i16>(
            5000.0f * (fl::sinf(6.2831853f * 261.63f * t) +
                       fl::sinf(6.2831853f * 329.63f * t) +
                       fl::sinf(6.2831853f * 392.00f * t)));
    }
    auto context = fl::make_shared<fl::audio::Context>(fl::audio::Sample(pcm, 0));
    auto detect = [&](fl::audio::detector::ChordDetector &detector) {
        detector.setConfidenceThreshold(0.1f);
        for (int frame = 0; frame < 4; ++frame) detector.update(context);
        return detector.getCurrentChord();
    };

    fl::audio::detector::ChordDetector control;
    const auto expected = detect(control);
    FL_REQUIRE(expected.isValid());

    fl::shared_ptr<fl::audio::detector::ChordDetector> detector;
    {
        // The detector itself is allocated; its template map is refused.
        fl_test::MallocBudget budget(1);
        detector = fl::make_shared<fl::audio::detector::ChordDetector>();
        FL_REQUIRE(budget.refused());
    }
    FL_REQUIRE(detector);
    const auto recovered = detect(*detector);
    FL_REQUIRE(recovered.isValid());
    FL_CHECK_EQ(recovered.rootNote, expected.rootNote);
    FL_CHECK(recovered.type == expected.type);
}
