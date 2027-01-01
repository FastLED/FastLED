// ok cpp include
// g++ --std=c++11 test.cpp


#include "fl/math/screenmap.h"
#include "fl/stl/new.h"
#include "test.h"
#include "fl/math/geometry.h"
#include "fl/stl/map.h"
#include "fl/stl/move.h"
#include "fl/stl/string.h"
#include "fl/stl/utility.h"
using namespace fl;
using fl::string;

FL_TEST_CASE("ScreenMap basic functionality") {
    // Create a screen map for 3 LEDs
    ScreenMap map(3);
    
    // Set some x,y coordinates
    map.set(0, {1.0f, 2.0f});
    map.set(1, {3.0f, 4.0f});
    map.set(2, {5.0f, 6.0f});
    
    // Test coordinate retrieval
    FL_CHECK(map[0].x == 1.0f);
    FL_CHECK(map[0].y == 2.0f);
    FL_CHECK(map[1].x == 3.0f);
    FL_CHECK(map[1].y == 4.0f);
    FL_CHECK(map[2].x == 5.0f);
    FL_CHECK(map[2].y == 6.0f);
    
    // Test length
    FL_CHECK(map.getLength() == 3);
    
    // Test diameter (default should be -1.0)
    FL_CHECK(map.getDiameter() == -1.0f);
    
    // Test mapToIndex (should give same results as operator[])
    auto coords = map.mapToIndex(1);
    FL_CHECK(coords.x == 3.0f);
    FL_CHECK(coords.y == 4.0f);
}

FL_TEST_CASE("ScreenMap JSON parsing") {
    const char* json = R"({
        "map": {
            "strip1": {
                "x": [10.5, 30.5, 50.5],
                "y": [20.5, 40.5, 60.5],
                "diameter": 2.5
            },
            "strip2": {
                "x": [15.0, 35.0],
                "y": [25.0, 45.0],
                "diameter": 1.5
            }
            
        }
    })";

    fl::flat_map<string, ScreenMap> segmentMaps;
    ScreenMap::ParseJson(json, &segmentMaps);

    ScreenMap& strip1 = segmentMaps["strip1"];
    ScreenMap& strip2 = segmentMaps["strip2"];

    // Check first strip

    FL_CHECK(strip1.getLength() == 3);
    FL_CHECK(strip1.getDiameter() == 2.5f);
    FL_CHECK(strip1[0].x == 10.5f);
    FL_CHECK(strip1[0].y == 20.5f);
    FL_CHECK(strip1[1].x == 30.5f);
    FL_CHECK(strip1[1].y == 40.5f);

    // Check second strip
    FL_CHECK(strip2.getLength() == 2);
    FL_CHECK(strip2.getDiameter() == 1.5f);
    FL_CHECK(strip2[0].x == 15.0f);
    FL_CHECK(strip2[0].y == 25.0f);
    FL_CHECK(strip2[1].x == 35.0f);
    FL_CHECK(strip2[1].y == 45.0f);
}

FL_TEST_CASE("ScreenMap multiple strips JSON serialization") {
    // Create a map with multiple strips
    fl::flat_map<fl::string, ScreenMap> originalMaps;
    
    // First strip
    ScreenMap strip1(2, 2.0f);
    strip1.set(0, {1.0f, 2.0f});
    strip1.set(1, {3.0f, 4.0f});
    originalMaps["strip1"] = strip1;
    
    // Second strip
    ScreenMap strip2(3, 1.5f);
    strip2.set(0, {10.0f, 20.0f});
    strip2.set(1, {30.0f, 40.0f});
    strip2.set(2, {50.0f, 60.0f});
    originalMaps["strip2"] = strip2;

    // Serialize to JSON string
    fl::string jsonStr;
    ScreenMap::toJsonStr(originalMaps, &jsonStr);

    // Deserialize back to a new map
    fl::flat_map<fl::string, ScreenMap> deserializedMaps;
    ScreenMap::ParseJson(jsonStr.c_str(), &deserializedMaps);

    // Verify first strip
    ScreenMap& deserializedStrip1 = deserializedMaps["strip1"];
    FL_CHECK(deserializedStrip1.getLength() == 2);
    FL_CHECK(deserializedStrip1.getDiameter() == 2.0f);
    FL_CHECK(deserializedStrip1[0].x == 1.0f);
    FL_CHECK(deserializedStrip1[0].y == 2.0f);
    FL_CHECK(deserializedStrip1[1].x == 3.0f);
    FL_CHECK(deserializedStrip1[1].y == 4.0f);

    // Verify second strip
    ScreenMap& deserializedStrip2 = deserializedMaps["strip2"];
    FL_CHECK(deserializedStrip2.getLength() == 3);
    FL_CHECK(deserializedStrip2.getDiameter() == 1.5f);
    FL_CHECK(deserializedStrip2[0].x == 10.0f);
    FL_CHECK(deserializedStrip2[0].y == 20.0f);
    FL_CHECK(deserializedStrip2[1].x == 30.0f);
    FL_CHECK(deserializedStrip2[1].y == 40.0f);
    FL_CHECK(deserializedStrip2[2].x == 50.0f);
    FL_CHECK(deserializedStrip2[2].y == 60.0f);
}

FL_TEST_CASE("ScreenMap getBounds functionality") {
    // Create a screen map with points at different coordinates
    ScreenMap map(4);
    map.set(0, {1.0f, 2.0f});
    map.set(1, {-3.0f, 4.0f});
    map.set(2, {5.0f, -6.0f});
    map.set(3, {-2.0f, -1.0f});
    
    // Get the bounds
    vec2f bounds = map.getBounds();
    
    // The bounds should be the difference between max and min values
    // Max X: 5.0, Min X: -3.0 => Width = 8.0
    // Max Y: 4.0, Min Y: -6.0 => Height = 10.0
    FL_CHECK(bounds.x == 8.0f);
    FL_CHECK(bounds.y == 10.0f);
    
    // Test with a single point
    ScreenMap singlePoint(1);
    singlePoint.set(0, {3.5f, 4.5f});
    vec2f singleBounds = singlePoint.getBounds();
    FL_CHECK(singleBounds.x == 0.0f);
    FL_CHECK(singleBounds.y == 0.0f);
    
    // Test with an empty map
    ScreenMap emptyMap(0);
    vec2f emptyBounds = emptyMap.getBounds();
    FL_CHECK(emptyBounds.x == 0.0f);
    FL_CHECK(emptyBounds.y == 0.0f);
}

FL_TEST_CASE("ScreenMap v2 JSON parsing — basic segments") {
    // v2: top-level `segments` array, each entry has its own x/y arrays.
    const char* json = R"({
        "version": 2,
        "groups": { "trunk": { "color": "#ffffff" } },
        "segments": [
            { "id": "a", "pin": 1, "group": "trunk",
              "x": [0.0, 1.0, 2.0], "y": [0.0, 0.0, 0.0] },
            { "id": "b", "pin": 2, "group": "trunk",
              "x": [10.0, 11.0], "y": [5.0, 5.0] }
        ]
    })";

    fl::flat_map<string, ScreenMap> segmentMaps;
    string err;
    bool ok = ScreenMap::ParseJson(json, &segmentMaps, &err);
    FL_CHECK(ok);
    FL_CHECK(segmentMaps.size() == 2);

    ScreenMap& a = segmentMaps["a"];
    FL_CHECK(a.getLength() == 3);
    FL_CHECK(a[0].x == 0.0f); FL_CHECK(a[0].y == 0.0f);
    FL_CHECK(a[1].x == 1.0f); FL_CHECK(a[1].y == 0.0f);
    FL_CHECK(a[2].x == 2.0f); FL_CHECK(a[2].y == 0.0f);

    ScreenMap& b = segmentMaps["b"];
    FL_CHECK(b.getLength() == 2);
    FL_CHECK(b[0].x == 10.0f); FL_CHECK(b[0].y == 5.0f);
    FL_CHECK(b[1].x == 11.0f); FL_CHECK(b[1].y == 5.0f);
}

FL_TEST_CASE("ScreenMap v2 JSON parsing — auto-detect without explicit version") {
    // Same shape as the test above but no "version" key — parser should still
    // route to v2 because the root has a `segments` array.
    const char* json = R"({
        "segments": [
            { "id": "x", "pin": 1, "group": "g",
              "x": [0.5, 1.5], "y": [2.5, 3.5] }
        ]
    })";

    fl::flat_map<string, ScreenMap> segmentMaps;
    string err;
    bool ok = ScreenMap::ParseJson(json, &segmentMaps, &err);
    FL_CHECK(ok);
    FL_CHECK(segmentMaps.size() == 1);
    ScreenMap& x = segmentMaps["x"];
    FL_CHECK(x.getLength() == 2);
    FL_CHECK(x[0].x == 0.5f); FL_CHECK(x[0].y == 2.5f);
    FL_CHECK(x[1].x == 1.5f); FL_CHECK(x[1].y == 3.5f);
}

FL_TEST_CASE("ScreenMap v2 JSON parsing — forks produce separate entries") {
    // A fork is just another segment with the same shape; in firmware-flat form
    // each fork twin gets its own keyed entry under its `id`.
    const char* json = R"({
        "version": 2,
        "groups": { "trunk": { "color": "#fff" }, "branch": { "color": "#f00" } },
        "segments": [
            { "id": "a", "pin": 1, "group": "trunk",
              "x": [0.0, 1.0, 2.0, 3.0, 4.0],
              "y": [0.0, 0.0, 0.0, 0.0, 0.0] },
            { "id": "b", "pin": 2, "group": "branch", "parent": "a", "offset": 2,
              "x": [2.0, 2.0, 2.0],
              "y": [0.0, 1.0, 2.0] }
        ]
    })";

    fl::flat_map<string, ScreenMap> segmentMaps;
    string err;
    bool ok = ScreenMap::ParseJson(json, &segmentMaps, &err);
    FL_CHECK(ok);
    FL_CHECK(segmentMaps.size() == 2);

    ScreenMap& a = segmentMaps["a"];
    FL_CHECK(a.getLength() == 5);
    FL_CHECK(a[0].x == 0.0f); FL_CHECK(a[2].x == 2.0f); FL_CHECK(a[4].x == 4.0f);

    ScreenMap& b = segmentMaps["b"];
    FL_CHECK(b.getLength() == 3);
    FL_CHECK(b[0].x == 2.0f); FL_CHECK(b[0].y == 0.0f);
    FL_CHECK(b[2].x == 2.0f); FL_CHECK(b[2].y == 2.0f);
}

FL_TEST_CASE("ScreenMap v2 JSON parsing — v1 file with explicit version=1 still works") {
    // Explicit "version": 1 should NOT trip v2 dispatch. Existing "map" path runs.
    const char* json = R"({
        "version": 1,
        "map": {
            "strip1": { "x": [1.0, 2.0], "y": [3.0, 4.0], "diameter": 0.25 }
        }
    })";

    fl::flat_map<string, ScreenMap> segmentMaps;
    string err;
    bool ok = ScreenMap::ParseJson(json, &segmentMaps, &err);
    FL_CHECK(ok);
    FL_CHECK(segmentMaps.size() == 1);
    ScreenMap& s = segmentMaps["strip1"];
    FL_CHECK(s.getLength() == 2);
    FL_CHECK(s.getDiameter() == 0.25f);
    FL_CHECK(s[0].x == 1.0f); FL_CHECK(s[1].y == 4.0f);
}

FL_TEST_CASE("ScreenMap v2 JSON parsing — malformed segments errors cleanly") {
    // Missing 'x' should produce an informative error string and return false.
    const char* json = R"({
        "version": 2,
        "segments": [
            { "id": "broken", "pin": 1, "group": "g", "y": [0.0, 1.0] }
        ]
    })";

    fl::flat_map<string, ScreenMap> segmentMaps;
    string err;
    bool ok = ScreenMap::ParseJson(json, &segmentMaps, &err);
    FL_CHECK(!ok);
    FL_CHECK(segmentMaps.size() == 0);
    FL_CHECK(err.size() > 0);
}

FL_TEST_CASE("ScreenMap v2 JSON parsing — EL geometry remains shape-native") {
    const char* json = R"({
        "version": 2,
        "segments": [
            { "id": "left", "pin": 1, "group": "g", "type": "el_panel",
              "x": [-20, -40, -40], "y": [0, -20, 20] },
            { "id": "wire", "pin": 2, "group": "g", "type": "el_wire",
              "x": [-10, 10], "y": [0, 0], "thickness": 5.0 },
            { "id": "right", "pin": 3, "group": "g", "type": "el_panel",
              "x": [20, 40, 40], "y": [0, -20, 20] }
        ]
    })";

    fl::flat_map<string, ScreenMap> segmentMaps;
    string err;
    FL_CHECK(ScreenMap::ParseJson(json, &segmentMaps, &err));
    FL_CHECK(segmentMaps.size() == 3);
    FL_CHECK(segmentMaps["left"].getLength() == 1);
    FL_CHECK(segmentMaps["wire"].getLength() == 1);
    FL_CHECK(segmentMaps["left"].hasShapes());
    FL_CHECK(segmentMaps["left"].getShapeCount() == 1);
    FL_CHECK(segmentMaps["left"].getShape(0).type == ScreenMap::Shape::EL_PANEL);
    FL_CHECK(segmentMaps["left"].getShape(0).vertices.size() == 3);
    FL_CHECK(segmentMaps["wire"].getShape(0).type == ScreenMap::Shape::EL_WIRE);
    FL_CHECK(segmentMaps["wire"].getShape(0).thickness == 5.0f);
    FL_CHECK(segmentMaps["wire"].getShape(0).vertices.size() == 2);
}

// Grouped tests
#include "tests/unit/fl/math/xymap.hpp"
#include "test_malloc_budget.h"

FL_TEST_FILE(FL_FILEPATH) {


FL_TEST_CASE("ScreenMap v2 emission omits an unset diameter") {
    // `mDiameter` defaults to -1 as a sentinel meaning "unset", and the
    // emitter wrote it out: every segment of a map with no diameter came back
    // carrying `"diameter":-1.000`, which is not a physical size. The field's
    // own comment asked for it to be skipped and had the sense inverted --
    // "Only serialized if it's not > 0.0f" -- which is presumably how the
    // writer came to do the opposite.
    //
    // Omitting round-trips identically, because both parser paths already
    // read an absent key back as -1. That is what this checks: the value
    // survives, the sentinel stops being published.
    fl::flat_map<fl::string, ScreenMap> maps;
    maps["unset"] = ScreenMap(2);           // no diameter given
    ScreenMap sized(2, 2.5f);
    maps["sized"] = sized;

    fl::string out;
    ScreenMap::toJsonStr(maps, &out);

    // One diameter in the output, not two.
    int diameters = 0;
    const fl::string needle("\"diameter\"");
    fl::size at = out.find(needle);
    while (at != fl::string::npos) {
        ++diameters;
        at = out.find(needle, at + needle.size());
    }
    FL_CHECK_EQ(diameters, 1);
    FL_CHECK(out.find(fl::string("-1")) == fl::string::npos);

    // And the round trip is unchanged for both.
    fl::flat_map<fl::string, ScreenMap> back;
    fl::string err;
    FL_REQUIRE(ScreenMap::ParseJson(out.c_str(), &back, &err));
    FL_CHECK_EQ(back["sized"].getDiameter(), 2.5f);
    FL_CHECK_EQ(back["unset"].getDiameter(), -1.0f);
}

FL_TEST_CASE("ScreenMap keeps every diameter it accepts through a round trip") {
    // The omission above is written as `diameter > 0.0f`, which skips more
    // than the sentinel: 0.0f and any other negative are dropped too, and
    // both parsers restore an absent key as -1.0f. So a caller who stored
    // 0.0f got -1.0f back from a round trip -- a value they never set, and
    // one `getDiameter()` agreed with only after the map had been through
    // JSON.
    //
    // The class now folds every non-positive value to the sentinel where it
    // is stored, so the two agree from the setter onward and the round trip
    // is the identity on everything the class holds. Checked here for the
    // sentinel itself, for zero, for another negative, and for a positive
    // size that must still survive.
    ScreenMap zero(2);
    zero.setDiameter(0.0f);
    FL_CHECK_EQ(zero.getDiameter(), -1.0f);

    ScreenMap negative(2, -2.0f);
    FL_CHECK_EQ(negative.getDiameter(), -1.0f);

    ScreenMap tiny(2, 0.25f);
    FL_CHECK_EQ(tiny.getDiameter(), 0.25f);

    fl::flat_map<fl::string, ScreenMap> maps;
    maps["zero"] = zero;
    maps["negative"] = negative;
    maps["tiny"] = tiny;

    fl::string out;
    ScreenMap::toJsonStr(maps, &out);

    fl::flat_map<fl::string, ScreenMap> back;
    fl::string err;
    FL_REQUIRE(ScreenMap::ParseJson(out.c_str(), &back, &err));
    FL_CHECK_EQ(back["zero"].getDiameter(), zero.getDiameter());
    FL_CHECK_EQ(back["negative"].getDiameter(), negative.getDiameter());
    FL_CHECK_EQ(back["tiny"].getDiameter(), tiny.getDiameter());

    // And nothing impossible reached the wire: no negative diameter, and a
    // positive one that is smaller than the old `> 0.0f` guard's threshold
    // is still published rather than quietly dropped.
    FL_CHECK(out.find(fl::string("\"diameter\":-")) == fl::string::npos);
    FL_CHECK(out.find(fl::string("\"diameter\"")) != fl::string::npos);
}

FL_TEST_CASE("ScreenMap v2 emission does not invent a pin") {
    // `toJson` used to write the literal `"pin1"` into every segment -- the
    // example value from the shape comment above the emitter, copied in as
    // data. The parser drops `pin` (it is wiring metadata with nowhere to
    // live on this side), so the round trip did not preserve the field, it
    // *rewrote* it: a file wired to pin1/pin2/pin3 came back with all three
    // on pin1, and a numeric `"pin": 7` came back as the string `"pin1"`.
    //
    // Wrong is worse than absent here. A consumer reading a rewritten pin
    // mis-wires a strip with no way to tell; a consumer reading a missing
    // optional key can see it is missing. Carrying the value through is
    // #3322, which needs a place to store it and a decision about the
    // `<int|str>` union.
    const char *kThreePins = R"({
      "version": 2,
      "segments": [
        { "id": "a", "pin": "pin1", "x": [0, 1], "y": [0, 1] },
        { "id": "b", "pin": "pin2", "x": [0, 1], "y": [0, 1] },
        { "id": "c", "pin": 7,      "x": [0, 1], "y": [0, 1] }
      ]
    })";
    fl::flat_map<fl::string, ScreenMap> maps;
    fl::string err;
    FL_REQUIRE(ScreenMap::ParseJson(kThreePins, &maps, &err));
    FL_REQUIRE_EQ(maps.size(), fl::size(3));

    fl::string out;
    ScreenMap::toJsonStr(maps, &out);

    // Not one pin, and not three: none. Checking the count rather than the
    // absence of "pin1" specifically, so re-introducing a different constant
    // fails this too.
    int pins = 0;
    const fl::string needle("\"pin\"");
    fl::size at = out.find(needle);
    while (at != fl::string::npos) {
        ++pins;
        at = out.find(needle, at + needle.size());
    }
    FL_CHECK_EQ(pins, 0);

    // And the geometry still round-trips, so this removed a field rather
    // than the emitter's output.
    fl::flat_map<fl::string, ScreenMap> again;
    FL_REQUIRE(ScreenMap::ParseJson(out.c_str(), &again, &err));
    FL_CHECK_EQ(again.size(), fl::size(3));
    FL_CHECK_EQ(again["b"].getLength(), fl::u32(2));
    FL_CHECK(again["b"][1].x == 1.0f);
}


namespace {
// Parses `json` with `allowed` allocations, for every `allowed` until nothing
// is refused. Each result is either refused or holds both strips in full.
void checkScreenMapRefusal(const char *json) {
    bool sawOutOfMemory = false;
    bool complete = false;
    for (int allowed = 0; allowed < 4096 && !complete; ++allowed) {
        fl::flat_map<fl::string, fl::ScreenMap> maps;
        fl::string error;
        bool parsed;
        bool refused;
        {
            fl_test::MallocBudget budget(allowed);
            parsed = fl::ScreenMap::ParseJson(json, &maps, &error);
            refused = budget.refused();
        }
        if (error == "Out of memory") {
            sawOutOfMemory = true;
            FL_CHECK_FALSE(parsed);
        }
        if (parsed) {
            FL_CHECK_EQ(maps.size(), 2u);
            for (const auto &entry : maps) {
                FL_CHECK_EQ(entry.second.getLength(), 2u);
            }
        }
        if (!refused) {
            complete = true;
            FL_REQUIRE(parsed);
        }
    }
    FL_CHECK(complete);
    FL_CHECK(sawOutOfMemory);
}
} // namespace

FL_TEST_CASE("ScreenMap v1 parse reports a strip it cannot store #5941") {
    checkScreenMapRefusal(R"({"map":{"a":{"x":[0,1],"y":[0,1]},"b":{"x":[2,3],"y":[2,3]}}})");
}

FL_TEST_CASE("ScreenMap v2 parse reports a segment it cannot store #5941") {
    checkScreenMapRefusal(R"({"version":2,"segments":[
        {"id":"a","x":[0,1],"y":[0,1]},{"id":"b","x":[2,3],"y":[2,3]}]})");
}

FL_TEST_CASE("ScreenMap lookup of a missing name changes nothing #5941") {
    fl::ScreenMap screenmap(3);
    fl::string error;
    FL_CHECK_FALSE(fl::ScreenMap::ParseJson(
        R"({"map":{"a":{"x":[0],"y":[0]}}})", "missing", &screenmap, &error));
    FL_CHECK_EQ(screenmap.getLength(), 3u);
    FL_CHECK_EQ(error, "ScreenMap not found: missing");
    FL_CHECK(fl::ScreenMap::ParseJson(
        R"({"map":{"a":{"x":[0],"y":[0]}}})", "a", &screenmap, &error));
    FL_CHECK_EQ(screenmap.getLength(), 1u);
}

}
