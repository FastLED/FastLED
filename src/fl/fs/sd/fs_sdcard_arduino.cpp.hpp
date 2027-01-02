// Arduino SD-card implementation. This file contains external Arduino library
// headers and definitions, so it must only be included by the SD implementation
// translation unit rather than exposed through FastLED's header graph.

#include "fl/stl/has_include.h"
#include "fl/fs/sd/fs_sdcard_arduino.h"
#include "platforms/is_platform.h"

// <SPI.h> is probed alongside the others because this block includes it
// unconditionally below. ESP8266 satisfied the SD.h/fs.h half of this guard --
// its core ships an unrelated <fs.h> for the flash filesystem -- while SPI was
// not on the include path, so the platform failed to build at all with
// "fatal error: SPI.h: No such file or directory". Every header this block
// needs has to be in the condition that admits it.
#if !defined(FL_IS_TEENSY) && FL_HAS_INCLUDE(<SD.h>) && FL_HAS_INCLUDE(<FS.h>) &&      \
    FL_HAS_INCLUDE(<SPI.h>)

// IWYU pragma: begin_keep
#include <SPI.h>
// IWYU pragma: end_keep
#ifdef USE_SDFAT
// IWYU pragma: begin_keep
#include <SdFat.h>
// IWYU pragma: end_keep
#else
// IWYU pragma: begin_keep
#include <SD.h>
// IWYU pragma: end_keep
#endif


#include "fl/stl/cstring.h"
#include "fl/stl/memory.h"
#include "fl/stl/string.h"
#include "fl/fs/fs.h"
#include "fl/stl/type_traits.h"
#include "fl/stl/noexcept.h"

namespace fl {

// Forward declare the smart pointer type for FsArduino
class FsArduino;
FASTLED_SHARED_PTR(FsArduino);

#ifdef USE_SDFAT
class SdFatFileHandle : public filebuf {
private:
    SdFile _file;
    string _path;
    bool mWriteFailed = false;

public:
    SdFatFileHandle(SdFile file, const char* path) FL_NO_EXCEPT : _file(fl::move(file)), _path(path) {}
    ~SdFatFileHandle() FL_NO_EXCEPT override {
        if (_file.isOpen()) {
            _file.close();
        }
    }

    bool is_open() const FL_NO_EXCEPT override {
        return _file.isOpen();
    }
    bool available() const FL_NO_EXCEPT override {
        auto f = const_cast<SdFatFileHandle*>(this);
        return f->_file.available() > 0;
    }
    fl::size_t size() const FL_NO_EXCEPT override {
        return _file.fileSize();
    }
    fl::size_t read(char *dst, fl::size_t bytesToRead) FL_NO_EXCEPT override {
        return _file.read(reinterpret_cast<u8*>(dst), bytesToRead); // ok reinterpret cast
    }
    using filebuf::read;
    fl::size_t write(const char *data, fl::size_t count) FL_NO_EXCEPT override {
        // Some versions return a negative number on failure.
        const long written = static_cast<long>(_file.write(data, count));
        const fl::size_t done = written > 0 ? static_cast<fl::size_t>(written) : 0;
        mWriteFailed = mWriteFailed || done != count;
        return done;
    }
    fl::size_t tell() FL_NO_EXCEPT override {
        return _file.curPosition();
    }
    const char* path() const FL_NO_EXCEPT override {
        return _path.c_str();
    }
    bool seek(fl::size_t pos, fl::seek_dir dir) FL_NO_EXCEPT override {
        if (dir == fl::seek_dir::beg) return _file.seekSet(pos);
        if (dir == fl::seek_dir::cur) return _file.seekCur(pos);
        return _file.seekEnd(pos);
    }
    using filebuf::seek;
    void close() FL_NO_EXCEPT override {
        // Closing writes out cached data, so it can fail too.
        if (_file.isOpen() && !_file.close()) {
            mWriteFailed = true;
        }
    }
    bool is_eof() const FL_NO_EXCEPT override {
        auto f = const_cast<SdFatFileHandle*>(this);
        return f->_file.available() <= 0;
    }
    bool has_error() const FL_NO_EXCEPT override { return mWriteFailed; }
    void clear_error() FL_NO_EXCEPT override { mWriteFailed = false; }
    int error_code() const FL_NO_EXCEPT override { return mWriteFailed ? 1 : 0; }
    const char* error_message() const FL_NO_EXCEPT override {
        return mWriteFailed ? "SD card write failed" : "No error";
    }
};
#else
class SDFileHandle : public filebuf {
private:
    File _file;
    string _path;
    string _vendorPath;
    // Written bytes that are not flushed yet are missing from _file.size().
    fl::size_t mWrittenEnd = 0;
    bool mWriteFailed = false;

public:
    SDFileHandle(File file, const char* path, const string& vendorPath) FL_NO_EXCEPT
        : _file(file), _path(path), _vendorPath(vendorPath) {}
    ~SDFileHandle() FL_NO_EXCEPT override {
        if (_file) {
            _file.close();
        }
    }

    bool is_open() const FL_NO_EXCEPT override {
        auto f = const_cast<File&>(_file);
        return static_cast<bool>(f);
    }
    bool available() const FL_NO_EXCEPT override {
        auto f = const_cast<File&>(_file);
        return f.available() > 0;
    }
    fl::size_t size() const FL_NO_EXCEPT override {
        auto f = const_cast<File&>(_file);
        const fl::size_t stored = f.size();
        return stored > mWrittenEnd ? stored : mWrittenEnd;
    }
    fl::size_t read(char *dst, fl::size_t bytesToRead) FL_NO_EXCEPT override {
        return _file.read(reinterpret_cast<u8*>(dst), bytesToRead); // ok reinterpret cast
    }
    using filebuf::read;
    fl::size_t write(const char *data, fl::size_t count) FL_NO_EXCEPT override {
        const fl::size_t done = _file.write(reinterpret_cast<const u8*>(data), count); // ok reinterpret cast
        mWriteFailed = mWriteFailed || done != count;
        const fl::size_t position = tell();
        if (done && position > mWrittenEnd) mWrittenEnd = position;
        return done;
    }
    fl::size_t tell() FL_NO_EXCEPT override {
        auto f = const_cast<File&>(_file);
        return f.position();
    }
    const char* path() const FL_NO_EXCEPT override {
        return _path.c_str();
    }
    bool seek(fl::size_t pos, fl::seek_dir dir) FL_NO_EXCEPT override {
        if (dir == fl::seek_dir::beg) return _file.seek(pos);
        // Arduino SD doesn't support cur/end natively
        if (dir == fl::seek_dir::cur) {
            auto f = const_cast<File&>(_file);
            return _file.seek(f.position() + pos);
        }
        return _file.seek(size() + pos);
    }
    using filebuf::seek;
    void close() FL_NO_EXCEPT override {
        if (_file) {
            _file.close();
            // The vendor close() hides a failed final write, and size() of an open
            // file can be out of date. Look at what was really stored.
            if (mWrittenEnd) {
                File stored = SD.open(_vendorPath.c_str(), FILE_READ);
                if (!stored || stored.size() < mWrittenEnd) mWriteFailed = true;
                if (stored) stored.close();
            }
        }
    }
    bool is_eof() const FL_NO_EXCEPT override {
        auto f = const_cast<File&>(_file);
        return f.available() <= 0;
    }
    bool has_error() const FL_NO_EXCEPT override { return mWriteFailed; }
    void clear_error() FL_NO_EXCEPT override { mWriteFailed = false; }
    int error_code() const FL_NO_EXCEPT override { return mWriteFailed ? 1 : 0; }
    const char* error_message() const FL_NO_EXCEPT override {
        return mWriteFailed ? "SD card write failed" : "No error";
    }
};
#endif

class FsArduino : public FsImpl {
private:
    int _cs_pin;
#ifdef USE_SDFAT
    SdFat _sd;
#else
    // Path for SD.open(), or empty if there is none. ESP32 rejects paths
    // without a leading slash.
    static string vendorPath(const char *name) FL_NO_EXCEPT {
        string path;
        if (!name || !*name) return path;
#ifdef FL_IS_ESP32
        if (*name != '/') path = "/";
#endif
        const fl::size_t expected = path.size() + fl::strlen(name);
        path += name;
        // Never open a truncated path if allocation failed.
        if (path.size() != expected) path.clear();
        return path;
    }
#endif

public:
    FsArduino(int cs_pin) FL_NO_EXCEPT : _cs_pin(cs_pin) {}

    bool begin() FL_NO_EXCEPT override {
#ifdef USE_SDFAT
        // Use the CS pin provided in constructor
        return _sd.begin(_cs_pin, SPI_HALF_SPEED);
#else
        return SD.begin(_cs_pin);
#endif
    }

    void end() FL_NO_EXCEPT override {
        // SD library doesn't have an end() method, but we can ensure files are closed
        // Note: This is a limitation of the Arduino SD library
    }

    filebuf_ptr openRead(const char *name) FL_NO_EXCEPT override {
#ifdef USE_SDFAT
        SdFile file;
        // Open file for reading
        if (!file.open(name, O_READ)) {
            return filebuf_ptr();
        }
        return fl::make_shared<SdFatFileHandle>(fl::move(file), name);
#else
        const string path = vendorPath(name);
        if (path.empty()) return filebuf_ptr();
        File file = SD.open(path.c_str(), FILE_READ);
        if (!file) {
            return filebuf_ptr();
        }
        return fl::make_shared<SDFileHandle>(fl::move(file), name, path);
#endif
    }

    filebuf_ptr openWrite(const char *name) FL_NO_EXCEPT override {
#ifdef USE_SDFAT
        SdFile file;
        if (!file.open(name, O_RDWR | O_CREAT | O_TRUNC)) {
            return filebuf_ptr();
        }
        return fl::make_shared<SdFatFileHandle>(fl::move(file), name);
#else
        const string path = vendorPath(name);
        if (path.empty()) return filebuf_ptr();
#ifdef FL_IS_ESP8266
        // FILE_WRITE appends here, and would ignore seek().
        File file = SD.open(path.c_str(), static_cast<u8>(FILE_WRITE & ~O_APPEND));
#elif defined(FL_IS_RP)
        // FILE_WRITE appends here too.
        File file = SD.open(path.c_str(), "w+");
#elif defined(FL_IS_ESP32)
        File file = SD.open(path.c_str(), FILE_WRITE);
#else
        // In the classic SD library FILE_WRITE appends to an old file. Stay
        // read-only until such a board has been checked.
        File file;
#endif
        if (!file) {
            return filebuf_ptr();
        }
        return fl::make_shared<SDFileHandle>(fl::move(file), name, path);
#endif
    }

};

// Implementation of the factory function to create SD card filesystem
inline FsImplPtr make_sdcard_filesystem(int cs_pin) FL_NO_EXCEPT {
    return fl::make_shared<FsArduino>(cs_pin);
}

} // namespace fl

#define FASTLED_HAS_SDCARD_ARDUINO_IMPL 1

#endif  // !defined(FL_IS_TEENSY) && FL_HAS_INCLUDE(<SD.h>) && FL_HAS_INCLUDE(<FS.h>)
