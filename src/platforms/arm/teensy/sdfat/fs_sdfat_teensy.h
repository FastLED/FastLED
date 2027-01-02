#pragma once

// Upstream-derived from the USE_SDFAT branch of
// src/platforms/fs_sdcard_arduino.hpp.

// Deliberately no `#include <SPI.h>` here. Every Teensy now routes SdFat
// through a FastLED-owned bus -- `LpspiBus` on Teensy 4 (FastLED#3971),
// `DspiBus` on Teensy 3.x/LC (FastLED#3972) -- and pulling the framework
// header in would keep the GPL/LGPL SPI implementation in the translation
// unit. `SdSpiDriver.h` supplies whichever transport header the platform
// actually needs.

// IWYU pragma: begin_keep
#include "platforms/arm/teensy/sdfat/SdFat.h"
// IWYU pragma: end_keep

#include "fl/stl/memory.h"
#include "fl/fs/fs.h"

namespace fl { namespace platforms { namespace teensy {

struct SdFatState {
    sdfat::SdFat sd;
    bool begun = false;
};

// Defined in file_system_sd.cpp.hpp so this private header never exposes
// the singleton implementation or its storage.
SdFatState &sdfat_state() FL_NO_EXCEPT;

class SdFatFileHandle : public filebuf {
  private:
    sdfat::SdFile mFile;
    fl::string mPath;
    bool mWriteFailed = false;

  public:
    SdFatFileHandle(sdfat::SdFile file, const char *path)
        : mFile(fl::move(file)), mPath(path) {}

    ~SdFatFileHandle() override {
        close();
    }

    bool is_open() const FL_NO_EXCEPT override {
        return mFile.isOpen();
    }

    bool available() const FL_NO_EXCEPT override {
        auto *self = const_cast<SdFatFileHandle *>(this);
        return self->mFile.available() > 0;
    }

    fl::size_t size() const FL_NO_EXCEPT override {
        return mFile.fileSize();
    }

    fl::size_t read(char *dst, fl::size_t bytes) FL_NO_EXCEPT override {
        return mFile.read(reinterpret_cast<fl::u8 *>(dst), bytes); // okay reinterpret cast
    }
    using filebuf::read;

    fl::size_t write(const char *data, fl::size_t count) FL_NO_EXCEPT override {
        const fl::size_t done = mFile.write(data, count);
        mWriteFailed = mWriteFailed || done != count;
        return done;
    }

    fl::size_t tell() FL_NO_EXCEPT override {
        return mFile.curPosition();
    }

    bool seek(fl::size_t pos, fl::seek_dir dir) FL_NO_EXCEPT override {
        if (dir == fl::seek_dir::beg) {
            return mFile.seekSet(pos);
        }
        if (dir == fl::seek_dir::cur) {
            return mFile.seekCur(pos);
        }
        return mFile.seekEnd(pos);
    }
    using filebuf::seek;

    const char *path() const FL_NO_EXCEPT override {
        return mPath.c_str();
    }

    void close() FL_NO_EXCEPT override {
        // Closing writes out cached data, so it can fail too.
        if (mFile.isOpen() && !mFile.close()) {
            mWriteFailed = true;
        }
    }

    bool is_eof() const FL_NO_EXCEPT override {
        auto *self = const_cast<SdFatFileHandle *>(this);
        return self->mFile.available() <= 0;
    }

    bool has_error() const override { return mWriteFailed; }
    void clear_error() override { mWriteFailed = false; }
    int error_code() const override { return mWriteFailed ? 1 : 0; }
    const char *error_message() const override {
        return mWriteFailed ? "SD card write failed" : "No error";
    }
};

class FsSdFatTeensy : public FsImpl {
  private:
    int mCsPin;
    bool mBegun = false;

  public:
    explicit FsSdFatTeensy(int cs_pin) : mCsPin(cs_pin) {}

    bool begin() FL_NO_EXCEPT override {
        SdFatState &sd_state = sdfat_state();
        sd_state.begun = sd_state.sd.begin(mCsPin, SPI_HALF_SPEED);
        mBegun = sd_state.begun;
        return mBegun;
    }

    void end() FL_NO_EXCEPT override {
        mBegun = false;
    }

    filebuf_ptr openRead(const char *path) FL_NO_EXCEPT override {
        if (!mBegun || !sdfat_state().begun) {
            return filebuf_ptr();
        }

        sdfat::SdFile file;
        if (!file.open(path, O_READ)) {
            return filebuf_ptr();
        }
        return fl::make_shared<SdFatFileHandle>(fl::move(file), path);
    }

    filebuf_ptr openWrite(const char *path) FL_NO_EXCEPT override {
        if (!mBegun || !sdfat_state().begun) {
            return filebuf_ptr();
        }
        sdfat::SdFile file;
        if (!file.open(path, O_RDWR | O_CREAT | O_TRUNC)) {
            return filebuf_ptr();
        }
        return fl::make_shared<SdFatFileHandle>(fl::move(file), path);
    }
};

inline FsImplPtr make_private_sdcard_filesystem(int cs_pin) FL_NO_EXCEPT {
    return fl::make_shared<FsSdFatTeensy>(cs_pin);
}

} } } // namespace fl::platforms::teensy

namespace fl {

inline FsImplPtr make_sdcard_filesystem(int cs_pin) FL_NO_EXCEPT {
    return platforms::teensy::make_private_sdcard_filesystem(cs_pin);
}

} // namespace fl
