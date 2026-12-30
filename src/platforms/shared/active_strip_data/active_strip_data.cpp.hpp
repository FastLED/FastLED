// IWYU pragma: private

#include "platforms/shared/active_strip_data/active_strip_data.h"
#include "platforms/shared/active_strip_tracker/active_strip_tracker.h"

#include "fl/stl/map.h"
#include "fl/stl/string.h"
#include "fl/stl/json.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"
// CLEDController is forward declared in header - no include needed


namespace fl {

void ActiveStripTracker::registerTracker() FL_NO_EXCEPT {
    const uintptr_t addr = fl::ptr_to_int(this);
    if (getTrackerMap().get(addr, &mId) && mId >= 0) return;
    mId = getNextId().fetch_add(1);
    if (!getTrackerMap().try_set(addr, mId)) mId = -1;
}

ActiveStripData &ActiveStripData::Instance() FL_NO_EXCEPT {
    return fl::Singleton<ActiveStripData>::instance();
}

void ActiveStripData::update(int id, u32 now, fl::span<const u8> pixel_data) FL_NO_EXCEPT {
    FL_UNUSED(now);
    if (id < 0) return;
    if (!mStripMap.try_set(id, pixel_data)) return;
}

void ActiveStripData::updateScreenMap(int id, const ScreenMap &screenmap) FL_NO_EXCEPT {
    if (id < 0) return;
    if (!mScreenMap.try_set(id, ScreenMap(screenmap))) return;
}

void ActiveStripData::onCanvasUiSet(CLEDController *strip,
                                   const ScreenMap &screenmap) FL_NO_EXCEPT {
    // Use the IdTracker for consistent strip ID management across all platforms
    int id = mIdTracker.getOrCreateId(strip);
    updateScreenMap(id, screenmap);
}

// NEW: JSON parsing using fl::json API (WORKING - parsing is fully functional)
bool ActiveStripData::parseStripJsonInfo(const char* jsonStr) FL_NO_EXCEPT {
    if (!jsonStr) return false;
    
    // Use the working fl::json parsing API
    auto json = fl::json::parse(jsonStr);
    
    if (!json.has_value() || !json.is_array()) {
        return false;
    }
    
    // Clear existing data - in a real implementation you might want to be more selective
    // mStripMap.clear();
    
    // Parse each strip in the array
    for (size_t i = 0; i < json.getSize(); ++i) {
        auto stripObj = json[static_cast<int>(i)];
        
        if (!stripObj.is_object()) {
            continue;
        }
        
        // Extract strip_id and type using safe defaults
        int stripId = stripObj["strip_id"] | -1;
        fl::string type = stripObj["type"] | fl::string("unknown");
        
        if (stripId < 0) {
            continue;
        }
        
        // For now, just validate the parsed data
        // In a real implementation, you might store configuration data
        // or update some internal state based on the parsed information
    }
    
    return true;
}

fl::string ActiveStripData::infoJsonString() FL_NO_EXCEPT {
    return infoJsonStringNew();
}

fl::string ActiveStripData::infoJsonStringNew() FL_NO_EXCEPT {
    // NEW API - Using fl::json creation API (PROPER IMPLEMENTATION)
    // 
    // This is the target implementation that the JSON creation API must support
    // Create a JSON array using the new fl::json API
    auto json = fl::json::createArray();
    
    // Add each strip as an object to the array
    for (const auto &pair : mStripMap) {
        int stripIndex = pair.first;
        auto stripObj = fl::json::createObject();
        stripObj.set("strip_id", stripIndex);
        stripObj.set("type", "r8g8b8");
        json.push_back(stripObj);
    }
    
    // Serialize the JSON structure
    return json.serialize();
}

} // namespace fl 
