#pragma once

#include "fl/stl/flat_map.h"
#include "fl/stl/shared_ptr.h"         // For FASTLED_SHARED_PTR macros
#include "fl/stl/vector.h"
#include "fl/audio/audio_frame.h"  // AudioFrame (stored in vectors)
#include "fl/fx/detail/fx_compositor.h"
#include "fl/fx/fx.h"
#include "fl/fx/time.h"
#include "fl/fx/video.h"
#include "fl/stl/stdint.h"
#include "fl/stl/noexcept.h"

namespace fl { namespace audio { class Processor; } }

// TimeFunction is defined in fx/time.h (fl::TimeFunction)

#ifndef FASTLED_FX_ENGINE_MAX_FX
#define FASTLED_FX_ENGINE_MAX_FX 64
#endif

namespace fl {

/**
 * @class FxEngine
 * @brief Manages and renders multiple visual effects (Fx) for LED strips.
 *
 * The FxEngine class is responsible for:
 * - Storing and managing a collection of visual effects (Fx objects)
 * - Handling transitions between effects
 * - Rendering the current effect or transition to an output buffer
 */
class FxEngine {
  public:
    typedef fl::flat_map<int, FxPtr> IntFxMap;
    /**
     * @brief Constructs an FxEngine with the specified number of LEDs.
     * @param numLeds The number of LEDs in the strip.
     */
    FxEngine(u16 numLeds, bool interpolate = true) FL_NO_EXCEPT;

    /**
     * @brief Destructor for FxEngine.
     */
    ~FxEngine() FL_NO_EXCEPT;

    /**
     * @brief Adds a new effect to the engine.
     * @param effect Pointer to the effect to be added.
     * @return The index of the added effect, or -1 if the effect couldn't be
     * added.
     */
    int addFx(FxPtr effect) FL_NO_EXCEPT;

    /**
     * @brief Adds a new effect to the engine. Allocate from static memory.
     *        This is not reference tracked and an object passed in must never
     * be deleted, as the engine will use a non tracking Ptr which may outlive
     *        a call to removeFx() and the engine will thefore not know that an
     *        object has been deleted. But if it's a static object that's
     *        then the object probably wasn't going to be deleted anyway.
     */
    int addFx(Fx &effect) FL_NO_EXCEPT { return addFx(fl::make_shared_no_tracking(effect)); }

    /**
     * @brief Requests removal of an effect from the engine, which might not
     * happen immediately (for example the Fx needs to finish a transition).
     * @param index The index of the effect to remove.
     * @return A pointer to the removed effect, or nullptr if the index was
     * invalid.
     */
    FxPtr removeFx(int index) FL_NO_EXCEPT;

    /**
     * @brief Retrieves an effect from the engine without removing it.
     * @param index The id of the effect to retrieve.
     * @return A pointer to the effect, or nullptr if the index was invalid.
     */
    FxPtr getFx(int index) FL_NO_EXCEPT;

    int getCurrentFxId() const FL_NO_EXCEPT { return mCurrId; }

    /**
     * @brief Renders the current effect or transition to the output buffer.
     * @param now The current time in milliseconds.
     * @param outputBuffer The buffer to render the effect into.
     */
    bool draw(fl::u32 now, fl::span<CRGB> outputBuffer) FL_NO_EXCEPT;

    /**
     * @brief Transitions to the next effect in the sequence.
     * @param duration The duration of the transition in milliseconds.
     * @return True if the transition was initiated, false otherwise.
     */
    bool nextFx(u16 transition_ms = 500) FL_NO_EXCEPT;

    /**
     * @brief Sets the next effect to transition to.
     * @param index The index of the effect to transition to.
     * @param duration The duration of the transition in milliseconds.
     * @return True if the transition was set, false if the index was invalid.
     */
    bool setNextFx(int index, u16 duration) FL_NO_EXCEPT;

    IntFxMap &_getEffects() FL_NO_EXCEPT { return mEffects; }

    /**
     * @brief Pushes an audio frame into the back buffer.
     *
     * Call this between draw() calls as audio samples arrive. During the
     * next draw(), all accumulated frames are frozen and delivered to
     * effects via DrawContext::audio.
     */
    void pushAudioFrame(const AudioFrame &frame) FL_NO_EXCEPT;

    /**
     * @brief Connects an audio processor for automatic audio delivery.
     *
     * Each draw() polls the processor's current levels and pushes one
     * AudioFrame. Wire once in setup(), forget about it.
     */
    void setAudio(fl::shared_ptr<fl::audio::Processor> proc) FL_NO_EXCEPT;

    /**
     * @brief Sets the speed of the fx engine, which will impact the speed of
     * all effects.
     * @param timeScale The new time scale value.
     */
    void setSpeed(float scale) FL_NO_EXCEPT { mTimeFunction.setSpeed(scale); }
    float getSpeed() const FL_NO_EXCEPT { return mTimeFunction.scale(); }

  private:
    void pollAudioProcessor(fl::u32 now) FL_NO_EXCEPT;
    bool applyPendingTransition(fl::u32 now) FL_NO_EXCEPT;

    int mCounter = 0;
    TimeWarp mTimeFunction;   // FxEngine controls the clock, to allow
                              // "time-bending" effects.
    IntFxMap mEffects;        ///< Collection of effects
    FxCompositor mCompositor; ///< Handles effect transitions and rendering
    int mCurrId;              ///< Id of the current effect
    u16 mDuration = 0;   ///< Duration of the current transition
    bool mDurationSet =
        false; ///< Flag indicating if a new transition has been set
    bool mInterpolate = true;

    // Double-buffered audio frame accumulator.
    // mAudioBack: frames pushed between draw() calls (write buffer).
    // mAudioFront: frozen snapshot passed to effects during draw() (read buffer).
    fl::vector<AudioFrame> mAudioFront;
    fl::vector<AudioFrame> mAudioBack;

    // Optional auto-polled audio source (set via setAudio()).
    fl::shared_ptr<fl::audio::Processor> mAudioProcessor;
};

} // namespace fl
