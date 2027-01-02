#pragma once

#include "fl/math/screenmap.h"  // IWYU pragma: keep
#include "fl/stl/mutex.h"
#include "fl/stl/singleton.h"
#include "fl/stl/vector.h"
#include "fl/math/xymap.h"  // IWYU pragma: keep
#include "fl/stl/string.h"  // IWYU pragma: keep
#include "fl/stl/int.h"
#include "fl/system/sketch_macros.h"
#include "fl/stl/noexcept.h"

#ifndef FASTLED_HAS_ENGINE_EVENTS
#define FASTLED_HAS_ENGINE_EVENTS SKETCH_HAS_LARGE_MEMORY
#endif // FASTLED_HAS_ENGINE_EVENTS


namespace fl {

class CLEDController;  // forward declaration
namespace task {
class Scheduler;
}

class EngineEvents {
  public:
    class Listener {
      public:
        // Note that the subclass must call EngineEvents::addListener(this) to
        // start listening. In the subclass destructor, the subclass should call
        // EngineEvents::removeListener(this).
        Listener() FL_NO_EXCEPT;
        virtual ~Listener() FL_NO_EXCEPT;
        virtual void onBeginFrame() FL_NO_EXCEPT {}
        virtual void onEndShowLeds() FL_NO_EXCEPT {}
        virtual void onEndFrame() FL_NO_EXCEPT {}
        virtual void onStripAdded(CLEDController *strip, fl::u32 num_leds) FL_NO_EXCEPT {
            (void)strip;
            (void)num_leds;
        }
        // Called to set the canvas for UI elements for a particular strip.
        virtual void onCanvasUiSet(CLEDController *strip,
                                   const ScreenMap &screenmap) FL_NO_EXCEPT {
            (void)strip;
            (void)screenmap;
        }
        virtual void onPlatformPreLoop() FL_NO_EXCEPT {}
        virtual void onPlatformPreLoop2() FL_NO_EXCEPT {}
        virtual void onExit() FL_NO_EXCEPT {}  // Called before engine shutdown
    };

    static void addListener(Listener *listener, int priority = 0) FL_NO_EXCEPT {
#if FASTLED_HAS_ENGINE_EVENTS
        EngineEvents::getInstance()->_addListener(listener, priority);
#else
        (void)listener;
        (void)priority;
#endif
    }

    static void removeListener(Listener *listener) FL_NO_EXCEPT {
#if FASTLED_HAS_ENGINE_EVENTS
        EngineEvents::getInstance()->_removeListener(listener);
#else
        (void)listener;
#endif
    }

    static bool hasListener(Listener *listener) FL_NO_EXCEPT {
#if FASTLED_HAS_ENGINE_EVENTS
        return EngineEvents::getInstance()->_hasListener(listener);
#else
        (void)listener;
        return false;
#endif
    }

    static void onBeginFrame() FL_NO_EXCEPT;

    static void onEndShowLeds() FL_NO_EXCEPT {
#if FASTLED_HAS_ENGINE_EVENTS
        EngineEvents::getInstance()->_onEndShowLeds();
#endif
    }

    static void onEndFrame() FL_NO_EXCEPT;

    static void onStripAdded(CLEDController *strip, fl::u32 num_leds) FL_NO_EXCEPT {
#if FASTLED_HAS_ENGINE_EVENTS
        EngineEvents::getInstance()->_onStripAdded(strip, num_leds);
#else
        (void)strip;
        (void)num_leds;
#endif
    }

    static void onCanvasUiSet(CLEDController *strip, const ScreenMap &xymap) FL_NO_EXCEPT {
#if FASTLED_HAS_ENGINE_EVENTS
        EngineEvents::getInstance()->_onCanvasUiSet(strip, xymap);
#else
        (void)strip;
        (void)xymap;
#endif
    }

    static void onPlatformPreLoop() FL_NO_EXCEPT {
#if FASTLED_HAS_ENGINE_EVENTS
        EngineEvents::getInstance()->_onPlatformPreLoop();
#endif
    }

    static void onExit() FL_NO_EXCEPT {
#if FASTLED_HAS_ENGINE_EVENTS
        EngineEvents::getInstance()->_onExit();
#endif
    }

    // Needed by fl::vector<T>
    EngineEvents() FL_NO_EXCEPT;
    ~EngineEvents() FL_NO_EXCEPT;

  private:
    // Frame tasks use one dedicated final listener so they remain available
    // when the general listener list is disabled on low-memory platforms.
    static void setFrameTaskListener(Listener *listener) FL_NO_EXCEPT;

    // Safe to add a listener during a callback, or while another thread renders.
    void _addListener(Listener *listener, int priority) FL_NO_EXCEPT;
    // Safe to remove self during a callback.
    void _removeListener(Listener *listener) FL_NO_EXCEPT;
    void _onBeginFrame() FL_NO_EXCEPT;
    void _onEndShowLeds() FL_NO_EXCEPT;
    void _onEndFrame() FL_NO_EXCEPT;
    void _dispatchFrame(void (Listener::*callback)()) FL_NO_EXCEPT;
    void _onStripAdded(CLEDController *strip, fl::u32 num_leds) FL_NO_EXCEPT;
    void _onCanvasUiSet(CLEDController *strip, const ScreenMap &xymap) FL_NO_EXCEPT;
    void _onPlatformPreLoop() FL_NO_EXCEPT;
    void _onExit() FL_NO_EXCEPT;
    bool _hasListener(Listener *listener) FL_NO_EXCEPT;
#if FASTLED_HAS_ENGINE_EVENTS
    struct Pair {
        Pair() FL_NO_EXCEPT = default;
        Listener *listener = nullptr;
        int priority = 0;
        Pair(Listener *listener, int priority) FL_NO_EXCEPT
            : listener(listener), priority(priority) {}
    };

    typedef fl::vector_inlined<Pair, 16> ListenerList;
    // Guards mListeners. Never held while a listener runs, and no other lock is
    // taken under it.
    fl::mutex mListenersMutex;
    ListenerList mListeners;
    ListenerList _copyListeners() FL_NO_EXCEPT;

    static EngineEvents *getInstance() FL_NO_EXCEPT;

    friend class fl::Singleton<EngineEvents>;
#endif  // FASTLED_HAS_ENGINE_EVENTS
    friend class task::Scheduler;
};

} // namespace fl
