#include "software_decoder.h"
#include "fl/stl/unique_ptr.h"
#include "fl/stl/string.h"
#include "fl/stl/cstring.h"  // for fl::memset() and fl::memcpy()
#include "fl/stl/noexcept.h"

namespace fl {
namespace third_party {

// Initialize static bitmap callbacks
nsgif_bitmap_cb_vt SoftwareGifDecoder::bitmapCallbacks_ = {
    SoftwareGifDecoder::bitmapCreate,
    SoftwareGifDecoder::bitmapDestroy,
    SoftwareGifDecoder::bitmapGetBuffer,
    nullptr, // set_opaque (optional)
    nullptr, // test_opaque (optional)
    nullptr, // modified (optional)
    nullptr  // get_rowspan (optional)
};

SoftwareGifDecoder::SoftwareGifDecoder(fl::PixelFormat format) FL_NO_EXCEPT
    : gif_(nullptr)
    , stream_(nullptr)
    , currentFrame_(nullptr)
    , ready_(false)
    , hasError_(false)
    , dataComplete_(false)
    , currentFrameIndex_(0)
    , endOfStream_(false) {
    (void)format; // Unused - libnsgif always outputs RGBA8888
}

SoftwareGifDecoder::~SoftwareGifDecoder() {
    end();
}

bool SoftwareGifDecoder::begin(fl::filebuf_ptr stream) FL_NO_EXCEPT {
    if (!stream) {
        setError("Invalid stream provided");
        return false;
    }

    stream_ = stream;

    if (!initializeDecoder()) {
        return false;
    }

    return loadMoreData();
}

void SoftwareGifDecoder::end() FL_NO_EXCEPT {
    cleanupDecoder();
    stream_ = nullptr;
    currentFrame_ = nullptr;
    ready_ = false;
    hasError_ = false;
    dataComplete_ = false;
    currentFrameIndex_ = 0;
    endOfStream_ = false;
    errorMessage_.clear();
    dataBuffer_.clear();
}

bool SoftwareGifDecoder::hasError(fl::string* msg) const FL_NO_EXCEPT {
    if (msg && hasError_) {
        *msg = errorMessage_;
    }
    return hasError_;
}

fl::DecodeResult SoftwareGifDecoder::decode() FL_NO_EXCEPT {
    if (hasError_) {
        return fl::DecodeResult::Error;
    }

    if (!ready_) {
        setError("Decoder not ready");
        return fl::DecodeResult::Error;
    }

    if (endOfStream_) {
        return fl::DecodeResult::EndOfStream;
    }

    // Try to decode current frame
    nsgif_bitmap_t* bitmap = nullptr;
    nsgif_error result = nsgif_frame_decode(gif_, currentFrameIndex_, &bitmap);

    switch (result) {
        case NSGIF_OK:
            currentFrame_ = convertBitmapToFrame(bitmap);
            if (!currentFrame_) {
                setError("Failed to convert bitmap to frame");
                return fl::DecodeResult::Error;
            }
            currentFrameIndex_++;
            return fl::DecodeResult::Success;

        case NSGIF_ERR_END_OF_DATA:
            if (!dataComplete_) {
                // Try to load more data
                if (loadMoreData()) {
                    return decode(); // Retry
                }
                if (hasError_) {
                    return fl::DecodeResult::Error;
                }
            }
            endOfStream_ = true;
            return fl::DecodeResult::EndOfStream;

        case NSGIF_ERR_ANIMATION_END:
            endOfStream_ = true;
            return fl::DecodeResult::EndOfStream;

        case NSGIF_ERR_OOM:
        case NSGIF_ERR_DATA:
        case NSGIF_ERR_BAD_FRAME:
        case NSGIF_ERR_DATA_FRAME:
        case NSGIF_ERR_DATA_COMPLETE:
        case NSGIF_ERR_FRAME_DISPLAY:
        default:
            setError(fl::string("GIF decode error: ") + nsgif_strerror(result));
            return fl::DecodeResult::Error;
    }
}

fl::Frame SoftwareGifDecoder::getCurrentFrame() FL_NO_EXCEPT {
    if (currentFrame_) {
        return *currentFrame_;
    }
    return fl::Frame(0); // Empty frame
}

bool SoftwareGifDecoder::hasMoreFrames() const FL_NO_EXCEPT {
    if (hasError_ || !ready_) {
        return false;
    }

    if (endOfStream_) {
        return false;
    }

    // Check if we have more frames available
    const nsgif_info_t* info = nsgif_get_info(gif_);
    if (!info) {
        return false;
    }

    return currentFrameIndex_ < info->frame_count || !dataComplete_;
}

fl::u32 SoftwareGifDecoder::getFrameCount() const FL_NO_EXCEPT {
    if (!ready_ || hasError_) {
        return 0;
    }

    const nsgif_info_t* info = nsgif_get_info(gif_);
    return info ? info->frame_count : 0;
}

bool SoftwareGifDecoder::seek(fl::u32 frameIndex) FL_NO_EXCEPT {
    if (!ready_ || hasError_) {
        return false;
    }

    const nsgif_info_t* info = nsgif_get_info(gif_);
    if (!info || frameIndex >= info->frame_count) {
        return false;
    }

    currentFrameIndex_ = frameIndex;
    endOfStream_ = false;
    return true;
}

fl::u16 SoftwareGifDecoder::getWidth() const FL_NO_EXCEPT {
    if (!ready_ || hasError_) {
        return 0;
    }

    const nsgif_info_t* info = nsgif_get_info(gif_);
    return info ? static_cast<fl::u16>(info->width) : 0;
}

fl::u16 SoftwareGifDecoder::getHeight() const FL_NO_EXCEPT {
    if (!ready_ || hasError_) {
        return 0;
    }

    const nsgif_info_t* info = nsgif_get_info(gif_);
    return info ? static_cast<fl::u16>(info->height) : 0;
}

bool SoftwareGifDecoder::isAnimated() const FL_NO_EXCEPT {
    return getFrameCount() > 1;
}

fl::u32 SoftwareGifDecoder::getLoopCount() const FL_NO_EXCEPT {
    if (!ready_ || hasError_) {
        return 0;
    }

    const nsgif_info_t* info = nsgif_get_info(gif_);
    return info ? static_cast<fl::u32>(info->loop_max) : 0;
}

bool SoftwareGifDecoder::initializeDecoder() FL_NO_EXCEPT {
    // Determine bitmap format based on output format
    // Use R8G8B8A8 explicitly to ensure byte order: 0xRR, 0xGG, 0xBB, 0xAA
    nsgif_bitmap_fmt_t bitmapFormat = NSGIF_BITMAP_FMT_R8G8B8A8;

    nsgif_error result = nsgif_create(&bitmapCallbacks_, bitmapFormat, &gif_);
    if (result != NSGIF_OK) {
        setError(fl::string("Failed to create GIF decoder: ") + nsgif_strerror(result));
        return false;
    }

    ready_ = true;
    return true;
}

void SoftwareGifDecoder::cleanupDecoder() FL_NO_EXCEPT {
    if (gif_) {
        nsgif_destroy(gif_);
        gif_ = nullptr;
    }
    ready_ = false;
}

void SoftwareGifDecoder::setError(const fl::string& message) FL_NO_EXCEPT {
    hasError_ = true;
    errorMessage_ = message;
    ready_ = false;
}

bool SoftwareGifDecoder::loadMoreData() FL_NO_EXCEPT {
    if (!stream_ || !gif_) {
        return false;
    }

    // Read up to 4096 bytes using a small 64-byte stack chunk so AVR stack
    // usage stays tiny and EOF (0-byte read) never reallocates dataBuffer_
    // behind libnsgif's stored input pointer.
    const fl::size maxRead = 4096;
    fl::u8 chunk[64];
    fl::size totalRead = 0;
    bool eofReached = false;

    while (totalRead < maxRead) {
        const fl::size want = fl::min(static_cast<fl::size>(sizeof(chunk)), maxRead - totalRead);
        const fl::size n = stream_->read(chunk, want);
        if (n == 0) {
            eofReached = true;
            break;
        }
        const fl::size oldSize = dataBuffer_.size();
        if (oldSize + n < oldSize) {
            setError("GIF stream exceeds addressable buffer size");
            return false;
        }
        dataBuffer_.resize(oldSize + n);
        if (dataBuffer_.size() < oldSize + n) {
            dataBuffer_.resize(oldSize);
            setError("Out of memory reading GIF stream");
            return false;
        }
        fl::memcpy(dataBuffer_.data() + oldSize, chunk, n);
        totalRead += n;
        if (n < want) {
            eofReached = true;
            break;
        }
    }

    if (totalRead == 0) {
        // No more data available, mark as complete without modifying dataBuffer_
        nsgif_data_complete(gif_);
        dataComplete_ = true;
        return false;
    }

    // Feed ALL accumulated data to libnsgif
    // libnsgif requires ALL data to be provided in each call to nsgif_data_scan
    nsgif_error result = nsgif_data_scan(gif_, dataBuffer_.size(), dataBuffer_.data());

    // Check if we've reached end of stream
    if (eofReached) {
        nsgif_data_complete(gif_);
        dataComplete_ = true;
    }

    if (result != NSGIF_OK && result != NSGIF_ERR_END_OF_DATA) {
        setError(fl::string("GIF data scan error: ") + nsgif_strerror(result));
        return false;
    }

    return true;
}

fl::shared_ptr<fl::Frame> SoftwareGifDecoder::convertBitmapToFrame(nsgif_bitmap_t* bitmap) FL_NO_EXCEPT {
    if (!bitmap) {
        setError("convertBitmapToFrame called with null bitmap");
        return nullptr;
    }

    GifBitmap* gifBitmap = static_cast<GifBitmap*>(bitmap);

    // Validate bitmap data
    if (!gifBitmap->pixels || gifBitmap->width == 0 || gifBitmap->height == 0) {
        setError("GIF bitmap has invalid data or dimensions");
        return nullptr;
    }

    fl::u8* rawData = gifBitmap->pixels.get();

    // Since libnsgif outputs RGBA8888, we need to handle the conversion properly
    // The Frame constructor expects the format we specify (outputFormat_)
    // but libnsgif always gives us RGBA8888 data

    // Create Frame with RGBA8888 format since that's what libnsgif provides
    // The Frame constructor will handle conversion to outputFormat_ via convertPixelsToRgb
    auto frame = fl::make_shared<fl::Frame>(
        rawData,
        gifBitmap->width,
        gifBitmap->height,
        fl::PixelFormat::RGBA8888,  // What libnsgif actually provides
        currentFrameIndex_ // Use frame index as timestamp
    );

    if (!frame || !frame->isValid()) {
        setError("Failed to create valid Frame from GIF bitmap");
        return nullptr;
    }

    return frame;
}

// Static callback implementations
nsgif_bitmap_t* SoftwareGifDecoder::bitmapCreate(int width, int height) FL_NO_EXCEPT {
    // Create a GifBitmap wrapper
    // Note: In environments without exceptions, new will return nullptr on failure
    GifBitmap* bitmap = new GifBitmap(static_cast<fl::u16>(width), static_cast<fl::u16>(height), 4); // 4 bytes per pixel for RGBA
    return static_cast<nsgif_bitmap_t*>(bitmap);
}

void SoftwareGifDecoder::bitmapDestroy(nsgif_bitmap_t* bitmap) FL_NO_EXCEPT {
    if (bitmap) {
        delete static_cast<GifBitmap*>(bitmap);
    }
}

fl::u8* SoftwareGifDecoder::bitmapGetBuffer(nsgif_bitmap_t* bitmap) FL_NO_EXCEPT {
    if (!bitmap) {
        return nullptr;
    }

    GifBitmap* gifBitmap = static_cast<GifBitmap*>(bitmap);
    return gifBitmap->pixels.get();
}

} // namespace third_party
} // namespace fl