// Unit tests for audio::detector::DynamicsAnalyzer

#include "test.h"
#include "fl/audio/audio_context.h"
#include "fl/audio/audio_processor.h"
#include "fl/audio/detector/dynamics_analyzer.h"
#include "fl/audio/detector/energy_analyzer.h"
#include "fl/audio/detector/key.h"
#include "fl/audio/detector/mood_analyzer.h"
#include "tests/unit/fl/audio/test_helpers.h"
#include "fl/stl/shared_ptr.h"

using namespace fl;
using fl::audio::test::makeSample;
using fl::audio::test::makeSilence;

FL_TEST_CASE("audio::detector::DynamicsAnalyzer - a full history replaces every old block") {
    audio::detector::DynamicsAnalyzer analyzer;
    const int history = 8;
    analyzer.setHistorySize(history);
    for (int i = 0; i < history; ++i) {
        analyzer.update(fl::make_shared<audio::Context>(makeSample(440.0f, i * 12)));
    }
    FL_CHECK_GT(analyzer.getAverageRMS(), 1000.0f);
    for (int i = 0; i < history; ++i) {
        analyzer.update(
            fl::make_shared<audio::Context>(makeSilence((history + i) * 12)));
    }
    FL_CHECK_EQ(analyzer.getAverageRMS(), 0.0f);
}

FL_TEST_CASE("audio::detector::DynamicsAnalyzer - constant loudness has no trend") {
    // 11 is an odd full history; 86 passes through every odd fill count.
    const int histories[] = {11, 86};
    for (int history : histories) {
        audio::detector::DynamicsAnalyzer analyzer;
        analyzer.setHistorySize(history);
        int crescendos = 0;
        analyzer.onCrescendo.add([&crescendos]() { ++crescendos; });
        for (int i = 0; i < history * 2; ++i) {
            analyzer.update(fl::make_shared<audio::Context>(makeSample(440.0f, i * 12)));
            analyzer.fireCallbacks();
            FL_CHECK_CLOSE(analyzer.getDynamicTrend(), 0.0f, 0.001f);
        }
        FL_CHECK_EQ(crescendos, 0);
    }
}

// A history of zero or fewer blocks keeps one: the average is the last block.
FL_TEST_CASE("audio::detector - a history size below one keeps one block") {
    audio::detector::DynamicsAnalyzer dynamics;
    audio::detector::EnergyAnalyzer energy;
    audio::detector::KeyDetector key;
    audio::detector::MoodAnalyzer mood;
    dynamics.setHistorySize(0);
    const int sizes[] = {0, -1};
    for (int size : sizes) {
        energy.setHistorySize(size);
        key.setAveragingFrames(size);
        mood.setAveragingFrames(size);
        for (int i = 0; i < 4; ++i) {
            auto context = fl::make_shared<audio::Context>(
                makeSample(440.0f, i * 12, 4000.0f * (i + 1)));
            dynamics.update(context);
            energy.update(context);
            key.update(context);
            mood.update(context);
            FL_CHECK_CLOSE(dynamics.getAverageRMS(), context->getRMS(), 0.01f);
            FL_CHECK_CLOSE(energy.getAverageEnergy(), context->getRMS(), 0.01f);
        }
    }
}

FL_TEST_CASE("audio::detector::MoodAnalyzer - a shorter history drops the old blocks") {
    audio::detector::MoodAnalyzer shrunk;
    audio::detector::MoodAnalyzer fresh;
    for (int i = 0; i < 10; ++i) {
        shrunk.update(fl::make_shared<audio::Context>(makeSample(5000.0f, i * 12)));
    }
    shrunk.setAveragingFrames(2);
    fresh.setAveragingFrames(2);
    for (int i = 10; i < 14; ++i) {
        auto context = fl::make_shared<audio::Context>(makeSample(110.0f, i * 12, 500.0f));
        shrunk.update(context);
        fresh.update(context);
    }
    FL_CHECK_CLOSE(shrunk.getArousal(), fresh.getArousal(), 0.0001f);
    FL_CHECK_CLOSE(shrunk.getValence(), fresh.getValence(), 0.0001f);
}

// Long enough to wrap every detector's history. Sanitizer builds check bounds.
FL_TEST_CASE("audio::Processor - all detectors run past their history") {
    audio::Processor proc;
    proc.getBeatConfidence();
    proc.getVibeBass();
    proc.getEnergy();
    proc.getBassLevel();
    proc.getVocalConfidence();
    proc.isSilent();
    proc.getTransientStrength();
    proc.getDynamicTrend();
    proc.getPitch();
    proc.getTempoBPM();
    proc.getBuildupIntensity();
    proc.getDropImpact();
    proc.isKick();
    proc.getCurrentNote();
    proc.getDownbeatConfidence();
    proc.getBackbeatConfidence();
    proc.getChordConfidence();
    proc.getKeyConfidence();
    proc.getMoodArousal();
    proc.getEqBass();
    for (int i = 0; i < 300; ++i) {
        // A tone every fourth block gives the beat detectors something to do.
        const float amplitude = (i % 4 == 0) ? 16000.0f : 2000.0f;
        proc.update(makeSample(110.0f * (1 + i % 7), i * 12, amplitude));
    }
    FL_CHECK_FALSE(proc.isSilent());
}
