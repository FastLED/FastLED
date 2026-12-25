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
    bool mPressSeen = false;      // The sketch has had a loop to see this press
    bool mReleasePending = false; // Released before the sketch saw the press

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
        const bool pressed = json | false;
        if (!pressed && mPressed && !mPressSeen) {
            mReleasePending = true;
            return;
        }
        setPressed(pressed);
    }

    // Called once per sketch loop. A press lasts at least one whole loop, so a
    // release that came too early takes effect here, one loop later.
    bool pollPressed() FL_NO_EXCEPT {
        if (mReleasePending && mPressSeen) {
            setPressed(false);
        }
        mPressSeen = mPressed;
        return mPressed;
    }

    // Accessors for the button state.
    bool isPressed() const FL_NO_EXCEPT { return mPressed; }
    void setPressed(bool pressed) FL_NO_EXCEPT {
        mPressed = pressed;
        mReleasePending = false;
        if (!pressed) {
            mPressSeen = false;
        }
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
    return mInternal->isPressed();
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
    bool currentPressed = mOwner->mInternal->pollPressed();
    mOwner->mClickedHappened =
        currentPressed && (currentPressed != mOwner->mPressedLast);
    mOwner->mPressedLast = currentPressed;
    if (mOwner->mClickedHappened) {
        mOwner->mClickedCount++;
    }
}

int JsonButtonImpl::id() const FL_NO_EXCEPT {
    return mInternal->id();
}

} // namespace fl
