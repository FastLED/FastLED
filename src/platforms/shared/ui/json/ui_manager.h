#pragma once

// IWYU pragma: private

#include "fl/stl/singleton.h"

#include "fl/stl/map.h"
#include "fl/stl/memory.h"
#include "fl/stl/set.h"
#include "fl/system/engine_events.h"

#include "fl/stl/json.h"
#include "fl/stl/json.h"
#include "fl/stl/function.h"
#include "platforms/shared/ui/json/ui_internal.h"
#include "fl/stl/noexcept.h"

namespace fl {

class JsonUiManager : fl::EngineEvents::Listener {
  public:
    using Callback = fl::function<void(const char *)>;
    JsonUiManager(Callback updateJs) FL_NO_EXCEPT;
    ~JsonUiManager();

    void addComponent(fl::weak_ptr<JsonUiInternal> component) FL_NO_EXCEPT;
    void removeComponent(fl::weak_ptr<JsonUiInternal> component) FL_NO_EXCEPT;

    // Force immediate processing of any pending updates (for testing)
    void processPendingUpdates() FL_NO_EXCEPT;

    // Internal representation.
    void updateUiComponents(const char *jsonStr) FL_NO_EXCEPT;
    void executeUiUpdates(const fl::json &doc) FL_NO_EXCEPT;
    void executeUiFlips(const fl::json &flips, const fl::json &updates) FL_NO_EXCEPT;

    void resetCallback(Callback updateJs) FL_NO_EXCEPT {
      mUpdateJs = updateJs;
    }

    JsonUiInternalPtr findUiComponent(const char* id_or_name) FL_NO_EXCEPT;


  private:
    
    typedef fl::VectorSet<fl::weak_ptr<JsonUiInternal>> JsonUIRefSet;

    void onEndFrame() FL_NO_EXCEPT override;

    fl::vector<JsonUiInternalPtr> getComponents() FL_NO_EXCEPT;
    void toJson(fl::json &json) FL_NO_EXCEPT;
    JsonUiInternalPtr findUiComponent(const fl::string& idStr) FL_NO_EXCEPT;

    Callback mUpdateJs;
    JsonUIRefSet mComponents;
    fl::mutex mMutex;

    // More changes of one control than this in one frame are not all replayed.
    static constexpr int kMaxFlips = 1000;

    bool mItemsAdded = false;
    // Changes received since the last frame, merged so the last value per
    // control wins. For an on/off control the overwritten changes are kept as
    // a count of flips and applied first, so a button still sees every press.
    // Both are bounded by the number of controls.
    fl::json mPendingFlips;
    fl::json mPendingJsonUpdate;
    bool mHasPendingUpdate = false;
};

} // namespace fl
