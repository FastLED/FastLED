// IWYU pragma: private

#include "fl/stl/json.h"
#include "fl/stl/json.h"
#include "platforms/shared/ui/json/button.h"
#include "platforms/shared/ui/json/ui.h"
#include "fl/stl/assert.h"
#include "fl/stl/noexcept.h"

namespace fl {

// Definition of the internal class that was previously in button_internal.h
class JsonUiButtonInternal : public JsonUiInternal {
private:
    bool mPressed;
    int mUnseenPresses = 0; // Presses the sketch has not been told about yet

public:
    // Constructor: Initializes the base JsonUiInternal with name, and sets initial pressed state.
    JsonUiButtonInternal(const fl::string& name, bool pressed = false)
 FL_NO_EXCEPT : JsonUiInternal(name), mPressed(pressed) {}

    // Override toJson to serialize the button's data directly.
    void toJson(fl::json& json) const FL_NO_EXCEPT override {
        json.set("name", name());
        json.set("type", "button");
        json.set("group", groupName());
        json.set("id", id());
        json.set("pressed", mPressed);
    }

    // Override updateInternal to handle updates from JSON.
    void updateInternal(const fl::json& json) FL_NO_EXCEPT override {
        setPressed(json | false);
    }

    // Takes one press the sketch has not seen, even if already released.
    bool takePress() FL_NO_EXCEPT {
        if (mUnseenPresses == 0) {
            return false;
        }
        --mUnseenPresses;
        return true;
    }

    // Accessors for the button state.
    bool isPressed() const FL_NO_EXCEPT { return mPressed; }
    void setPressed(bool pressed) FL_NO_EXCEPT {
        if (pressed && !mPressed) {
            ++mUnseenPresses;
        }
        mPressed = pressed;
    }
};

JsonButtonImpl::JsonButtonImpl(const string &name) FL_NO_EXCEPT {
    // Create an instance of the new internal class
    mInternal = fl::make_shared<JsonUiButtonInternal>(name, false);

    // Register the component with the JsonUiManager
    addJsonUiComponent(mInternal);
    mUpdater.init(this);
}

JsonButtonImpl::~JsonButtonImpl() { 
    // Ensure the component is removed from the global registry
    removeJsonUiComponent(fl::weak_ptr<JsonUiInternal>(mInternal));
}

JsonButtonImpl &JsonButtonImpl::Group(const fl::string &name) FL_NO_EXCEPT {
    mInternal->setGroup(name);
    return *this;
}

bool JsonButtonImpl::clicked() const FL_NO_EXCEPT { return mClickedHappened; }

const string &JsonButtonImpl::name() const FL_NO_EXCEPT { return mInternal->name(); }

void JsonButtonImpl::toJson(fl::json &json) const FL_NO_EXCEPT {
    mInternal->toJson(json);
}

bool JsonButtonImpl::isPressed() const FL_NO_EXCEPT {
    if (!mInternal) {
        FL_ASSERT(false, "JsonButtonImpl::isPressed() called before initialization");
        return false;  // Return default value if not initialized
    }
    return mShowPress || mInternal->isPressed();
}

int JsonButtonImpl::clickedCount() const FL_NO_EXCEPT { return mClickedCount; }

fl::string JsonButtonImpl::groupName() const FL_NO_EXCEPT { return mInternal->groupName(); }

void JsonButtonImpl::setGroup(const fl::string &groupName) FL_NO_EXCEPT { mInternal->setGroup(groupName); }

void JsonButtonImpl::click() FL_NO_EXCEPT { 
    mInternal->setPressed(true); 
}

void JsonButtonImpl::Updater::init(JsonButtonImpl *owner) FL_NO_EXCEPT {
    mOwner = owner;
    fl::EngineEvents::addListener(this);
}

JsonButtonImpl::Updater::~Updater() { fl::EngineEvents::removeListener(this); }

void JsonButtonImpl::Updater::onPlatformPreLoop2() FL_NO_EXCEPT {
    // clicked() drops for a loop between two presses, so that code watching it
    // for changes sees both.
    mOwner->mClickedHappened =
        !mOwner->mClickedHappened && mOwner->mInternal->takePress();
    mOwner->mShowPress = mOwner->mClickedHappened;
    if (mOwner->mClickedHappened) {
        mOwner->mClickedCount++;
    }
}

void JsonButtonImpl::Updater::onEndFrame() FL_NO_EXCEPT {
    mOwner->mShowPress = false;
}

int JsonButtonImpl::id() const FL_NO_EXCEPT {
    return mInternal->id();
}

} // namespace fl
