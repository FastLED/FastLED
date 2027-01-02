// Test for the filesystem implementation
//
// This test demonstrates how to use the test filesystem that maps SD card
// operations to real hard drive paths in the testing environment.
//
// Usage in tests:
// 1. Use StubFileSystem static methods to create test files and directories:
//    - StubFileSystem::createDirectory("test_dir")
//    - StubFileSystem::createTextFile("test_dir/test.txt", "content")
// 2. Call setTestFileSystemRoot("test_dir") to set the root directory
// 3. Create a FileSystem instance and call beginSd()
// 4. Use normal FileSystem methods (openRead, readText, etc.)
// 5. Clean up using StubFileSystem static methods:
//    - StubFileSystem::removeFile("test_dir/test.txt")
//    - StubFileSystem::removeDirectory("test_dir")
//
// This allows testing SD card functionality without requiring actual SD hardware
// and keeps all file operations centralized in the stub platform implementation.

#include "test.h"

#include "fl/audio/audio.h"
#include "fl/codec/mp3.h"
#include "fl/fs/fs.h"
#include "fl/fx/video.h"
#include "fl/math/screenmap.h"
#include "fl/stl/detail/memory_file_handle.h"
#ifdef FASTLED_TESTING
#include "platforms/stub/fs_stub.hpp"
#include "fl/stl/stdint.h"
#include "fl/stl/algorithm.h"
#include "fl/stl/string.h"
#include "fl/stl/new.h"
#include "fl/stl/vector.h"
#include "test.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/int.h"

FL_TEST_FILE(FL_FILEPATH) {
#endif


// RAII helper to ensure cleanup happens even on test failure
class TestDirGuard {
    fl::string mDir;
    fl::vector<fl::string> mFiles;
    fl::vector<fl::string> mSubdirs;
public:
    explicit TestDirGuard(const fl::string& dir) : mDir(dir) {
        // Clean up any leftover state from previous failed runs
        cleanup();
        // Create fresh directory
        fl::StubFileSystem::createDirectory(mDir.c_str());
    }

    ~TestDirGuard() {
        cleanup();
        fl::setTestFileSystemRoot(""); // Clear global state
    }

    void addFile(const fl::string& path) {
        mFiles.push_back(path);
    }

    void addSubdir(const fl::string& path) {
        mSubdirs.push_back(path);
    }

private:
    void cleanup() {
        // Force remove entire directory tree to handle any leftover state
        // This ensures cleanup even if subdirectories/files exist from failed runs
        fl::StubFileSystem::forceRemoveDirectory(mDir.c_str());
    }
};

FL_TEST_CASE("FileSystem test with real hard drive") {
    // Create a temporary test directory and file
    fl::string test_dir = "test_filesystem_temp";
    fl::string test_file = "test_data.txt";
    fl::string test_content = "Hello, FastLED filesystem test!";

    // RAII guard ensures cleanup even on test failure
    TestDirGuard guard(test_dir);

    // Create test file
    fl::string full_path = test_dir;
    full_path.append("/");
    full_path.append(test_file);
    guard.addFile(full_path);
    FL_REQUIRE(fl::StubFileSystem::createTextFile(full_path.c_str(), test_content.c_str()));

    // Set the test filesystem root
    fl::setTestFileSystemRoot(test_dir.c_str());

    // Verify the root was set
    FL_CHECK_EQ(fl::string(fl::getTestFileSystemRoot()), test_dir);

    // Create filesystem and test reading
    fl::FileSystem fs;
    bool ok = fs.beginSd(5); // CS pin doesn't matter for test implementation
    FL_REQUIRE(ok);

    // Try to read the test file
    fl::ifstream handle = fs.openRead(test_file.c_str());
    FL_REQUIRE(handle.is_open());

    // Check file size
    FL_CHECK_EQ(handle.size(), test_content.length());

    // Read the content
    fl::vector<uint8_t> buffer(test_content.length());
    fl::size bytes_read = handle.read(buffer.data(), buffer.size());
    FL_CHECK_EQ(bytes_read, test_content.length());

    // Verify content
    fl::string read_content;
    read_content.assign((const char*)buffer.data(), buffer.size());
    FL_CHECK_EQ(read_content, test_content);

    // Test seeking
    FL_REQUIRE(handle.seek(7)); // Seek to position 7 ("FastLED...")
    fl::vector<uint8_t> seek_buffer(7);
    fl::size seek_bytes = handle.read(seek_buffer.data(), seek_buffer.size());
    FL_CHECK_EQ(seek_bytes, 7);
    fl::string seek_content;
    seek_content.assign((const char*)seek_buffer.data(), seek_buffer.size());
    FL_CHECK_EQ(seek_content, "FastLED");

    // Clean up
    handle.close();
    fs.end();

    // TestDirGuard destructor handles cleanup
}

FL_TEST_CASE("FileSystem test with subdirectories") {
    // Create a nested directory structure
    fl::string test_dir = "test_fs_nested";
    fl::string sub_dir = "data";
    fl::string test_file = "video.rgb";
    fl::string test_content = "RGB video data here";

    // RAII guard ensures cleanup even on test failure
    TestDirGuard guard(test_dir);

    // Create subdirectory
    fl::string sub_dir_path = test_dir;
    sub_dir_path.append("/");
    sub_dir_path.append(sub_dir);
    guard.addSubdir(sub_dir_path);
    FL_REQUIRE(fl::StubFileSystem::createDirectory(sub_dir_path.c_str()));

    // Create test file in subdirectory
    fl::string full_path = sub_dir_path;
    full_path.append("/");
    full_path.append(test_file);
    guard.addFile(full_path);
    FL_REQUIRE(fl::StubFileSystem::createTextFile(full_path.c_str(), test_content.c_str()));

    // Set the test filesystem root
    fl::setTestFileSystemRoot(test_dir.c_str());

    // Create filesystem and test reading from subdirectory
    fl::FileSystem fs;
    bool ok = fs.beginSd(5);
    FL_REQUIRE(ok);

    // Try to read the test file using forward slash path
    fl::string file_path = sub_dir;
    file_path.append("/");
    file_path.append(test_file);
    fl::ifstream handle = fs.openRead(file_path.c_str());
    FL_REQUIRE(handle.is_open());

    // Read and verify content
    fl::vector<uint8_t> buffer(test_content.length());
    fl::size bytes_read = handle.read(buffer.data(), buffer.size());
    FL_CHECK_EQ(bytes_read, test_content.length());

    fl::string read_content;
    read_content.assign((const char*)buffer.data(), buffer.size());
    FL_CHECK_EQ(read_content, test_content);

    // Clean up
    handle.close();
    fs.end();

    // TestDirGuard destructor handles cleanup
}

FL_TEST_CASE("FileSystem test with text file reading") {
    // Test the readText functionality
    fl::string test_dir = "test_fs_text";
    fl::string test_file = "config.json";
    fl::string test_content = R"({
    "led_count": 100,
    "fps": 30,
    "brightness": 255
})";

    // RAII guard ensures cleanup even on test failure
    TestDirGuard guard(test_dir);

    // Create test file
    fl::string full_path = test_dir;
    full_path.append("/");
    full_path.append(test_file);
    guard.addFile(full_path);
    FL_REQUIRE(fl::StubFileSystem::createTextFile(full_path.c_str(), test_content.c_str()));

    // Set the test filesystem root
    fl::setTestFileSystemRoot(test_dir.c_str());

    // Create filesystem and test text reading
    fl::FileSystem fs;
    bool ok = fs.beginSd(5);
    FL_REQUIRE(ok);

    // Read text file
    fl::string content;
    bool read_ok = fs.readText(test_file.c_str(), &content);
    FL_REQUIRE(read_ok);

    // Normalize line endings (remove \r characters) for cross-platform compatibility
    fl::string content_str;
    for (fl::size i = 0; i < content.size(); ++i) {
        if (content[i] != '\r') {
            content_str += content[i];
        }
    }

    FL_CHECK_EQ(content_str, test_content);

    // Clean up
    fs.end();

    // TestDirGuard destructor handles cleanup
}

// RAII helper for tests that use existing test data (no directory creation)
class TestRootGuard {
public:
    explicit TestRootGuard(const char* root) {
        fl::setTestFileSystemRoot(root);
    }

    ~TestRootGuard() {
        fl::setTestFileSystemRoot(""); // Clear global state
    }
};

FL_TEST_CASE("FileSystem - openWrite creates, seeks and replaces") {
    fl::string dir = "test_filesystem_write";
    TestDirGuard guard(dir);
    FL_REQUIRE(fl::StubFileSystem::createDirectory(dir));
    guard.addFile("test_filesystem_write/out.bin");
    fl::setTestFileSystemRoot(dir.c_str());
    fl::FileSystem fs;
    FL_REQUIRE(fs.beginSd(5));
    fl::string content;
    {
        fl::filebuf_ptr file = fs.openWrite("out.bin");
        FL_REQUIRE(file);
        FL_CHECK_EQ(file->write("hello world", 11), fl::size(11));
        FL_REQUIRE(file->seek(0, fl::seek_dir::beg));
        FL_CHECK_EQ(file->write("J", 1), fl::size(1));
        FL_CHECK_FALSE(file->has_error());
    }
    FL_REQUIRE(fs.readText("out.bin", &content));
    FL_CHECK_EQ(content, fl::string("Jello world"));
    { // opening again starts over
        fl::filebuf_ptr file = fs.openWrite("out.bin");
        FL_REQUIRE(file);
        file->write("hi", 2);
    }
    content.clear();
    FL_REQUIRE(fs.readText("out.bin", &content));
    FL_CHECK_EQ(content, fl::string("hi"));
    FL_CHECK_FALSE(fs.openWrite("no_such_dir/out.bin"));
}

FL_TEST_CASE("ofstream - the end of the file is not an error when writing") {
    // Empty, this reports end-of-file, as a new file on an SD card does.
    fl::ofstream out(fl::make_shared<fl::memorybuf>(4));
    FL_CHECK_TRUE(out.good());
    out.write("ab", 2);
    FL_CHECK_TRUE(out.good());
    // Only two more bytes fit.
    out.write("cdef", 4);
    FL_CHECK_FALSE(out.good());
    FL_CHECK_TRUE(out.fail());
}

FL_TEST_CASE("FileSystem - a missing medium is reported") {
    class Missing : public fl::FsImpl {
      public:
        bool begin() FL_NO_EXCEPT override { return false; }
        void end() FL_NO_EXCEPT override {}
        fl::filebuf_ptr openRead(const char *) FL_NO_EXCEPT override {
            return fl::filebuf_ptr();
        }
    };
    fl::FileSystem fs;
    FL_CHECK_FALSE(fs.openWrite("x"));
    FL_CHECK_FALSE(fs.begin(fl::make_shared<Missing>()));
    FL_CHECK_FALSE(fs.openWrite("x")); // read-only unless a backend says so
}

FL_TEST_CASE("FileSystem test with binary file loading") {
    // Test loading a binary JPEG file to verify byte-accurate reading

    // Set the test filesystem root to the tests directory
    // RAII guard ensures global state is cleared after test
    TestRootGuard guard("tests");

    // Create filesystem and test reading binary file
    fl::FileSystem fs;
    bool ok = fs.beginSd(5);
    FL_REQUIRE(ok);

    // Try to read the JPEG test file
    fl::ifstream handle = fs.openRead("data/codec/file.jpg");
    FL_REQUIRE(handle.is_open());

    // JPEG files should start with FF D8 (JPEG SOI marker)
    uint8_t jpeg_header[2];
    fl::size bytes_read = handle.read(jpeg_header, 2);
    FL_CHECK_EQ(bytes_read, 2);
    FL_CHECK_EQ(jpeg_header[0], 0xFF);
    FL_CHECK_EQ(jpeg_header[1], 0xD8);

    // Check that we can get the file size
    fl::size file_size = handle.size();
    FL_CHECK(file_size > 0);

    // Test seeking to the end to check for JPEG EOI marker (FF D9)
    FL_REQUIRE(handle.seek(file_size - 2));
    uint8_t jpeg_footer[2];
    bytes_read = handle.read(jpeg_footer, 2);
    FL_CHECK_EQ(bytes_read, 2);
    FL_CHECK_EQ(jpeg_footer[0], 0xFF);
    FL_CHECK_EQ(jpeg_footer[1], 0xD9);

    // Test reading the entire file into a buffer
    FL_REQUIRE(handle.seek(0));
    fl::vector<uint8_t> file_buffer(file_size);
    bytes_read = handle.read(file_buffer.data(), file_size);
    FL_CHECK_EQ(bytes_read, file_size);

    // Verify JPEG header and footer in the buffer
    FL_CHECK_EQ(file_buffer[0], 0xFF);
    FL_CHECK_EQ(file_buffer[1], 0xD8);
    FL_CHECK_EQ(file_buffer[file_size - 2], 0xFF);
    FL_CHECK_EQ(file_buffer[file_size - 1], 0xD9);

    // Clean up
    handle.close();
    fs.end();

    // TestRootGuard destructor clears global state
}

// The decoder or Video returned by an open*() helper reads the file after the
// helper has returned, so the file must still be open then.
FL_TEST_CASE("FileSystem::openVideo returns a video that can read its file") {
    const char* dir = "test_fs_open_video";
    TestDirGuard guard(dir);
    // Two 4-pixel raw RGB frames: all 'A' (65), then all 'a' (97).
    const fl::string path = fl::string(dir) + "/clip.rgb";
    FL_REQUIRE(fl::StubFileSystem::createTextFile(
        path.c_str(), "AAAAAAAAAAAAaaaaaaaaaaaa"));
    guard.addFile(path);
    fl::setTestFileSystemRoot(dir);

    fl::FileSystem fs;
    FL_REQUIRE(fs.beginSd(5));
    fl::Video video = fs.openVideo("clip.rgb", 4, 1.0f, 2);
    FL_CHECK(video.error().empty());
    video.setFade(0, 0);
    fl::CRGB leds[4];
    FL_CHECK(video.draw(1000, leds));
    FL_CHECK_EQ(leds[0], fl::CRGB(65, 65, 65));
    FL_CHECK_EQ(leds[3], fl::CRGB(65, 65, 65));
    FL_CHECK(video.draw(1500, leds));
    FL_CHECK_GT(static_cast<int>(leds[0].r), 65);
    FL_CHECK_LT(static_cast<int>(leds[0].r), 97);
}

FL_TEST_CASE("FileSystem::openMp3 returns a decoder that can read its file") {
    TestRootGuard guard("tests");
    fl::FileSystem fs;
    FL_REQUIRE(fs.beginSd(5));
    fl::string error;
    fl::Mp3DecoderPtr decoder =
        fs.openMp3("data/codec/jazzy_percussion.mp3", &error);
    FL_REQUIRE(decoder);
    fl::audio::Sample sample;
    int frames = 0;
    while (frames < 3 && decoder->decodeNextFrame(&sample)) {
        ++frames;
    }
    FL_CHECK_EQ(frames, 3);
}

FL_TEST_CASE("FileSystem::openMpeg1Video returns a video that can read its file") {
    TestRootGuard guard("tests");
    fl::FileSystem fs;
    FL_REQUIRE(fs.beginSd(5));
    fl::Video video = fs.openMpeg1Video("data/codec/file.mpeg", 4, 30.0f, 2);
    FL_CHECK(video.error().empty());
    video.setFade(0, 0);
    fl::CRGB leds[4];
    FL_CHECK(video.draw(1000, leds));
    int total = 0;
    for (const fl::CRGB& led : leds) {
        total += led.r + led.g + led.b;
    }
    FL_CHECK_GT(total, 0);

    // Later frames must be decoded too; the clip's frames differ.
    const fl::CRGB first = leds[0];
    bool changed = false;
    for (int i = 1; i < 20 && !changed; ++i) {
        FL_CHECK(video.draw(1000 + i * 20, leds));
        changed = leds[0] != first;
    }
    FL_CHECK(changed);
}

FL_TEST_CASE("FileSystem::openMpeg1Video rejects a clip smaller than the display") {
    TestRootGuard guard("tests");
    fl::FileSystem fs;
    FL_REQUIRE(fs.beginSd(5));
    // The clip is 2x2.
    fl::Video video = fs.openMpeg1Video("data/codec/file.mpeg", 4096, 30.0f, 2);
    FL_CHECK_FALSE(video.error().empty());
}

FL_TEST_CASE("FileSystem::readScreenMap reports bad JSON without an error string") {
    const char* dir = "test_fs_bad_screenmap";
    TestDirGuard guard(dir);
    const fl::string path = fl::string(dir) + "/map.json";
    FL_REQUIRE(fl::StubFileSystem::createTextFile(path.c_str(), "not json"));
    guard.addFile(path);
    fl::setTestFileSystemRoot(dir);

    fl::FileSystem fs;
    FL_REQUIRE(fs.beginSd(5));
    fl::ScreenMap map;
    fl::flat_map<fl::string, fl::ScreenMap> maps;
    FL_CHECK_FALSE(fs.readScreenMap("map.json", "strip1", &map));
    FL_CHECK_FALSE(fs.readScreenMaps("map.json", &maps));
}

} // FL_TEST_FILE
