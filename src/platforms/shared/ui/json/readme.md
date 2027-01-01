# JsonUI Implementation Guide

The JsonUI system provides a platform-agnostic way to create interactive UI components that communicate via JSON. This guide explains how to integrate JsonUI into your platform.

## Overview

JsonUI components emit JSON events when they are added, destroyed, or updated. A JsonUIManager manages internal state and handles bidirectional communication between the sketch and the platform.

## Architecture

The JsonUI system consists of several key components:

- **JsonUiInternal**: Core component that holds the JSON serialization and update callbacks
- **JsonUiManager**: Platform-agnostic manager that tracks components and handles JSON communication
- **Platform Implementation**: Platform-specific code that bridges JsonUiManager to the platform's UI system
- **UI Components**: High-level components (Slider, Button, etc.) that users interact with

## ITL Dependencies

The JsonUI system makes extensive use of FastLED's Internal Template Library:

- `fl::weak_ptr<T>`: Weak references allow UI elements to be removed on the client side and removed by the UIManager on the next frame.
- `fl::function<T>`: Function objects for callbacks
- `fl::vector<T>`: Dynamic arrays for component storage
- `fl::string`: String handling
- `fl::mutex` / `fl::unique_lock`: Thread-safe operations
- `fl::EngineEvents::Listener`: Lifecycle event handling
- `fl::Singleton<T>`: Singleton pattern for managers
- `fl::VectorSet<T>`: Sets for component tracking

## Platform Integration Steps

### 1. Register the Platform Handler

FastLED owns a single internal `JsonUiManager`. Create it by passing your outbound function to `fl::setJsonUiHandlers()`. It returns the function you call with updates from your UI.

```cpp
#include "platforms/shared/ui/json/ui.h"

static void sendToUi(const char* jsonStr) {
    // Platform-specific code to send JSON to your UI system.
    // Called when components are added or change.
}

static fl::JsonUiUpdateInput gUpdateInput;

void initUi() {
    gUpdateInput = fl::setJsonUiHandlers(sendToUi);
}
```

Passing an empty function destroys the manager.

### 2. Component Registration

Components call `fl::addJsonUiComponent()` / `fl::removeJsonUiComponent()` themselves; platforms do not implement them. Components created before `setJsonUiHandlers()` are queued and added when the manager is created.

### 3. Handle JSON Updates from Platform UI

When your platform UI sends updates back to the sketch:

```cpp
void handleUiUpdate(const char* jsonStr) {
    gUpdateInput(jsonStr);
}
```

The update is an object keyed by component ID (or name), with the new value as the value:
```json
{
    "123": 42,
    "456": true
}
```

### 4. Engine Events Integration

The JsonUiManager automatically integrates with FastLED's EngineEvents system:

- **onEndFrame()**: Applies pending UI updates, then sends the JSON array if components were added or changed

## JSON Protocol

### Component Registration (Sketch → Platform)

When components are added, the JsonUiManager sends a JSON array:

```json
[
    {
        "name": "brightness",
        "type": "slider", 
        "id": 123,
        "value": 128,
        "min": 0,
        "max": 255,
        "group": "lighting"
    },
    {
        "name": "reset",
        "type": "button",
        "id": 456, 
        "pressed": false,
        "group": "controls"
    }
]
```

### Component Updates (Platform → Sketch)

Platform UI sends updates back keyed by component ID:

```json
{
    "123": 200,
    "456": true
}
```

## WASM Reference

`platforms/wasm/ui.cpp.hpp` calls `setJsonUiHandlers()` and is a working reference.

## Thread Safety

The JsonUiManager uses `fl::mutex` for thread-safe operations. Key considerations:

- Component registration/removal is thread-safe
- JSON updates are deferred to the main loop via EngineEvents
- Component state updates use mutex locks during JSON operations
- If your platform doesn't have threading then the mutex will be a fake implementation.

## Error Handling

- Weak pointers prevent crashes when components are destroyed
- Invalid JSON updates are silently ignored
- Components automatically clean up on destruction

## Available UI Components

The system provides these built-in components:

- **JsonSlider**: Numeric input with min/max/step
- **JsonButton**: Click/press detection  
- **JsonCheckbox**: Boolean toggle
- **JsonDropdown**: Selection from options
- **JsonNumberField**: Numeric text input
- **JsonAudio**: Audio-related controls
- **JsonTitle**: Display-only text header
- **JsonDescription**: Display-only text description
- **JsonHelp**: Markdown help text

The classes are named `JsonSliderImpl`, `JsonButtonImpl`, and so on; sketches use them through `fl::UISlider`, `fl::UIButton`, etc.

Each component follows the same pattern:
1. Create JsonUiInternal with update/toJson callbacks
2. Call addJsonUiComponent() in constructor
3. Call removeJsonUiComponent() in destructor
4. Implement JSON serialization and update handling
