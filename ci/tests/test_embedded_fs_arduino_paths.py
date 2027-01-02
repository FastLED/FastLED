"""Run the production Arduino storage adapters against a strict vendor boundary."""

import shutil
from dataclasses import dataclass
from pathlib import Path

import pytest
from running_process import RunningProcess


SRC = Path(__file__).resolve().parents[2] / "src"
COMMON = r"""
#pragma once
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#define FL_NO_EXCEPT noexcept
#define FL_IS_ESP32
#define FASTLED_SHARED_PTR(type) using type##Ptr = std::shared_ptr<type>
#define FL_HAS_INCLUDE(header) __has_include(header)
namespace fl {
using u8 = std::uint8_t; using size_t = std::size_t;
using string = std::string;
using std::strlen;
using std::make_shared; using std::move;
enum class seek_dir { beg, cur, end };
class filebuf {
public:
    virtual ~filebuf() = default;
    virtual bool is_open() const noexcept = 0;
    virtual bool available() const noexcept = 0;
    virtual size_t size() const noexcept = 0;
    virtual size_t read(char*, size_t) noexcept = 0;
    virtual size_t write(const char*, size_t) noexcept = 0;
    virtual size_t tell() noexcept = 0;
    virtual const char* path() const noexcept = 0;
    virtual bool seek(size_t, seek_dir) noexcept = 0;
    virtual void close() noexcept = 0;
    virtual bool is_eof() const noexcept = 0;
    virtual bool has_error() const noexcept = 0;
    virtual void clear_error() noexcept = 0;
    virtual int error_code() const noexcept = 0;
    virtual const char* error_message() const noexcept = 0;
};
using filebuf_ptr = std::shared_ptr<filebuf>;
class FsImpl {
public:
    virtual ~FsImpl() = default;
    virtual bool begin() noexcept = 0;
    virtual void end() noexcept = 0;
    virtual filebuf_ptr openRead(const char*) noexcept = 0;
    virtual filebuf_ptr openWrite(const char*) noexcept { return {}; }
};
using FsImplPtr = std::shared_ptr<FsImpl>;
}
class File {
    bool valid = false;
    bool directory = false;
    bool writing = false;
    std::size_t offset = 0;
    std::size_t end = 0;
    // Copies of a File share this, as they do in the vendor class.
    struct Stat { std::size_t size; bool stale; };
    std::shared_ptr<Stat> stat = std::make_shared<Stat>(Stat{0, false});
public:
    // Size of the file on the medium.
    static std::size_t& stored() { static std::size_t s = 7; return s; }
    // Bytes the medium can hold. Buffered writes succeed past this.
    static std::size_t& capacity() { static std::size_t c = 1000; return c; }
    static File writable() { File f(false); f.writing = true; stored() = 0; return f; }
    File() = default;
    File(bool directory) : valid(true), directory(directory) { stat->size = stored(); }
    explicit operator bool() const { return valid; }
    bool isDirectory() const { return directory; }
    void close() { flush(); valid = false; }
    // Like arduino-esp32: written bytes do not count until they are flushed, and
    // only a write, not a flush, makes size() look at the medium again.
    std::size_t size() const {
        if (stat->stale) { stat->size = stored(); stat->stale = false; }
        return directory ? 0 : stat->size;
    }
    void flush() {
        if (valid && writing) stored() = end < capacity() ? end : capacity();
    }
    std::size_t position() const { return offset; }
    std::size_t available() const { return valid ? size() - offset : 0; }
    bool seek(std::size_t position) { offset = position; return valid; }
    std::size_t read(unsigned char* out, std::size_t count) {
        if (!valid) return 0;
        const auto available = size() - offset;
        if (count > available) count = available;
        std::memcpy(out, "payload" + offset, count); offset += count; return count;
    }
    std::size_t write(const unsigned char*, std::size_t count) {
        if (!valid || !writing) return 0;
        stat->stale = true; offset += count; if (offset > end) end = offset;
        return count;
    }
};
struct StrictFs {
    unsigned fileOpens = 0;
    bool begin(int) { return true; }
    File open(const char* name, const char* mode) {
        if (!std::strcmp(mode, "w")) {
            return std::strcmp(name, "/file.bin") ? File() : File::writable();
        }
        if (!std::strcmp(name, "/")) return File(true);
        if (!std::strcmp(name, "/file.bin")) { ++fileOpens; return File(false); }
        return File();
    }
};
static StrictFs LittleFS;
static StrictFs SD;
#define FILE_READ "r"
#define FILE_WRITE "w"
"""


@dataclass(frozen=True, slots=True)
class Adapter:
    include: str
    factory: str
    vendor: str


LITTLEFS = Adapter(
    '#include "platforms/arduino/fs/embedded_fs_arduino.hpp"\n',
    "fl::platforms::makeArduinoEmbeddedFs(false)",
    "LittleFS",
)
SDCARD = Adapter(
    '#include "fl/fs/sd/fs_sdcard_arduino.cpp.hpp"\n',
    "fl::make_sdcard_filesystem(5)",
    "SD",
)


@pytest.mark.parametrize("adapter", [LITTLEFS, SDCARD], ids=["littlefs", "sd"])
@pytest.mark.parametrize("path", ["file.bin", "/file.bin"])
def test_arduino_storage_paths_and_writes(
    tmp_path: Path, path: str, adapter: Adapter
) -> None:
    compiler = shutil.which("c++") or shutil.which("clang++")
    if compiler is None:
        pytest.skip("C++ compiler required for Arduino adapter path probe")
    (tmp_path / "common.h").write_text(COMMON)
    for name in (
        "fl/stl/has_include.h",
        "fl/stl/cstring.h",
        "fl/fs/fs.h",
        "fl/fs/file_handle.h",
        "fl/stl/memory.h",
        "fl/stl/noexcept.h",
        "fl/stl/string.h",
        "FS.h",
        "LittleFS.h",
        "SD.h",
        "SPI.h",
        "fl/stl/type_traits.h",
        "fl/fs/sd/fs_sdcard_arduino.h",
    ):
        header = tmp_path / name
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text('#include "common.h"\n')
    fixture = tmp_path / "probe.cpp"
    fixture.write_text(
        f"{adapter.include}"
        "int main() {\n"
        f" auto fs = {adapter.factory};\n"
        " if (!fs || !fs->begin()) return 1;\n"
        f' auto file = fs->openRead("{path}");\n'
        " if (!file || !file->is_open() || file->size() != 7) return 2;\n"
        f' if (std::strcmp(file->path(), "{path}")) return 3;\n'
        " char bytes[8] = {};\n"
        ' if (file->read(bytes, 7) != 7 || std::strcmp(bytes, "payload")) return 4;\n'
        f" if ({adapter.vendor}.fileOpens != 1) return 5;\n"
        ' if (fs->openRead("") || fs->openRead(nullptr)) return 6;\n'
        f' auto out = fs->openWrite("{path}");\n'
        ' if (!out || out->write("abcdef", 6) != 6 || out->has_error()) return 7;\n'
        " if (out->size() != 6) return 8;\n"
        " if (!out->seek(2, fl::seek_dir::beg) || out->write(bytes, 1) != 1) return 9;\n"
        " if (!out->seek(0, fl::seek_dir::end) || out->tell() != 6) return 10;\n"
        ' if (file->write("x", 1) != 0 || !file->has_error()) return 11;\n'
        " out->close();\n"
        " if (out->has_error()) return 12;\n"
        f' auto sized = fs->openWrite("{path}");\n'
        ' if (sized->write("abcdef", 6) != 6 || sized->size() != 6) return 15;\n'
        " sized->close();\n"
        " if (sized->has_error()) return 16;\n"
        # The device fills up with bytes still in the vendor's buffer.
        f' auto full = fs->openWrite("{path}");\n'
        " File::capacity() = 4;\n"
        ' if (full->write("abcdef", 6) != 6 || full->has_error()) return 13;\n'
        " full->close();\n"
        " if (!full->has_error()) return 14;\n"
        " return 0;\n}\n"
    )
    executable = tmp_path / "probe"
    build = RunningProcess.run(
        [
            compiler,
            "-std=c++11",
            "-O0",
            "-g",
            f"-I{tmp_path}",
            f"-I{SRC}",
            str(fixture),
            "-o",
            str(executable),
        ],
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        timeout=60,
    )
    assert build.returncode == 0, build.stdout
    result = RunningProcess.run(
        [str(executable)],
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        timeout=30,
    )
    assert result.returncode == 0, result.stdout
