// Unit tests for audio::detector::DynamicsAnalyzer

#include "test.h"
#include "fl/audio/audio_context.h"
#include "fl/audio/audio_processor.h"
#include "fl/audio/detector/dynamics_analyzer.h"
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
