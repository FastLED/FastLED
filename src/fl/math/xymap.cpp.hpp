
#include "fl/stl/stdint.h"
#include "fl/stl/cstring.h"
#include "fl/math/math.h"
#include "fl/stl/compiler_control.h"
#include "fl/math/screenmap.h"
#include "fl/math/xymap.h"
#include "fl/math/xmap.h"
#include "fl/stl/noexcept.h"

namespace fl {

ScreenMap XYMap::toScreenMap() const FL_NO_EXCEPT {
    const u16 length = width * height;
    ScreenMap out(length);
    for (u16 w = 0; w < width; w++) {
        for (u16 h = 0; h < height; h++) {
            u16 index = mapToIndex(w, h);
            vec2f p = {static_cast<float>(w), static_cast<float>(h)};
            out.set(index, p);
        }
    }
    // Store a shared_ptr to this XYMap so it can be used for encoding
    out.setSourceXYMap(fl::make_shared<XYMap>(*this));
    return out;
}

XYMap XYMap::constructWithUserFunction(u16 width, u16 height,
                                       XYFunction xyFunction, u16 offset) FL_NO_EXCEPT {
    XYMap out(width, height, kFunction);
    out.xyFunction = xyFunction;
    out.mOffset = offset;
    return out;
}

XYMap XYMap::constructRectangularGrid(u16 width, u16 height,
                                      u16 offset) FL_NO_EXCEPT {
    XYMap out(width, height, kLineByLine);
    out.mOffset = offset;
    return out;
}

XYMap XYMap::constructWithLookUpTable(u16 width, u16 height,
                                      const u16 *lookUpTable,
                                      u16 offset) FL_NO_EXCEPT {
    XYMap out(width, height, kLookUpTable);
    out.mLookUpTable = fl::make_shared<LUT16>(width * height);
    // A null table means "allocate it, I will fill it" -- which is what
    // `fromXMap` below asks for, and it used to `memcpy` from nullptr and
    // segfault every caller of `Channel::setScreenMap(const XMap&)`
    // (#4201). `LUT16` zeroes its storage, so the unfilled case is an
    // identity-free map rather than garbage.
    if (lookUpTable != nullptr) {
        fl::memcpy(out.mLookUpTable->getDataMutable(), lookUpTable,
                   width * height * sizeof(u16));
    }
    out.mOffset = offset;
    return out;
}

XYMap XYMap::constructSerpentine(u16 width, u16 height,
                                 u16 offset) FL_NO_EXCEPT {
    XYMap out(width, height, true);
    out.mOffset = offset;
    return out;
}

XYMap XYMap::fromXMap(const XMap& xmap) FL_NO_EXCEPT {
    // Create an XYMap with width=xmap.length and height=1
    // This treats the 1D strip as a 2D grid with height 1
    u16 length = xmap.getLength();

    // Null rather than a table: the LUT is allocated here and filled just
    // below, which is what the null case in `constructWithLookUpTable`
    // exists for.
    auto out = XYMap::constructWithLookUpTable(length, 1, nullptr);
    fl::shared_ptr<LUT16> lut = fl::make_shared<LUT16>(length);
    u16* data = lut->getDataMutable();

    // Fill the LUT with xmap's mappings
    for (u16 i = 0; i < length; i++) {
        data[i] = xmap.mapToIndex(i);
    }

    out.mLookUpTable = lut;
    return out;
}

XYMap::XYMap(u16 width, u16 height, bool is_serpentine,
             u16 offset)
    FL_NO_EXCEPT : type(is_serpentine ? kSerpentine : kLineByLine), width(width),
      height(height), mOffset(offset) {}

void XYMap::mapPixels(const CRGB *input, CRGB *output) const FL_NO_EXCEPT {
    u16 pos = 0;
    for (u16 y = 0; y < height; y++) {
        for (u16 x = 0; x < width; x++) {
            u16 i = pos++;
            output[i] = input[mapToIndex(x, y)];
        }
    }
}

void XYMap::convertToLookUpTable() FL_NO_EXCEPT {
    if (type == kLookUpTable) {
        return;
    }
    mLookUpTable = fl::make_shared<LUT16>(width * height);
    u16 *data = mLookUpTable->getDataMutable();
    for (u16 y = 0; y < height; y++) {
        for (u16 x = 0; x < width; x++) {
            // Store the local index; mapToIndex adds the offset on lookup.
            data[y * width + x] = static_cast<u16>(mapToIndex(x, y) - mOffset);
        }
    }
    type = kLookUpTable;
    xyFunction = nullptr;
}

void XYMap::setRectangularGrid() FL_NO_EXCEPT {
    type = kLineByLine;
    xyFunction = nullptr;
    mLookUpTable.reset();
}

u16 XYMap::mapToIndex(const u16 &x, const u16 &y) const FL_NO_EXCEPT {
    u16 index;
    switch (type) {
    case kSerpentine: {
        u16 xx = x % width;
        u16 yy = y % height;
        index = xy_serpentine(xx, yy, width, height);
        break;
    }
    case kLineByLine: {
        u16 xx = x % width;
        u16 yy = y % height;
        index = xy_line_by_line(xx, yy, width, height);
        break;
    }
    case kFunction:
        if (xyFunction) {
            index = xyFunction(x, y, width, height);
        } else {
            // Null function pointer — fall back to line-by-line to avoid crash.
            // This can happen due to cross-DLL static initialization order issues.
            index = xy_line_by_line(x, y, width, height);
        }
        break;
    case kLookUpTable:
        index = mLookUpTable->getData()[y * width + x];
        break;
    default:
        return 0;
    }
    return index + mOffset;
}

u16 XYMap::getWidth() const FL_NO_EXCEPT { return width; }

u16 XYMap::getHeight() const FL_NO_EXCEPT { return height; }

u16 XYMap::getTotal() const FL_NO_EXCEPT { return width * height; }

XYMap::XyMapType XYMap::getType() const FL_NO_EXCEPT { return type; }

XYMap::XYMap(u16 width, u16 height, XyMapType type)
    FL_NO_EXCEPT : type(type), width(width), height(height), mOffset(0) {}

} // namespace fl
