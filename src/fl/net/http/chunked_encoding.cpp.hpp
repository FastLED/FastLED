#pragma once

#include "fl/net/http/chunked_encoding.h"
#include "fl/stl/stdio.h"  // fl::snprintf — avoids _svfprintf_r (#2773 item 1.1)
#include "fl/stl/string.h"
#include "fl/stl/limits.h"
#include "fl/stl/noexcept.h"

namespace fl {
namespace net {
namespace http {

// ChunkedReader implementation

ChunkedReader::ChunkedReader() FL_NO_EXCEPT
    : mState(READ_SIZE), mChunkSize(0), mBytesRead(0), mHasError(false) {
}

void ChunkedReader::feed(fl::span<const u8> data) FL_NO_EXCEPT {
    if (mHasError || mState == STATE_FINAL) {
        return;
    }
    // Compact only after at least half the buffer has been consumed.
    if (mOffset && mOffset >= mBuffer.size() / 2) {
        size_t remaining = mBuffer.size() - mOffset;
        for (size_t i = 0; i < remaining; ++i) mBuffer[i] = mBuffer[mOffset + i];
        mBuffer.resize(remaining);
        mLineScan -= mOffset;
        mOffset = 0;
    }
    mBuffer.insert(mBuffer.end(), data.begin(), data.end());

    // Process buffer based on current state
    while (true) {
        switch (mState) {
        case READ_SIZE: {
            // Parse chunk size (hex) until CRLF
            if (parseChunkSize(mChunkSize)) {
                if (mChunkSize == 0) {
                    // Final chunk (size 0)
                    mState = READ_FINAL_TRAILERS;
                    break;
                } else {
                    // Start reading chunk data
                    mState = READ_DATA;
                    mBytesRead = 0;
                }
            } else {
                // Not enough data to parse size
                return;
            }
            break;
        }
        case READ_DATA: {
            // Read chunk data (mChunkSize bytes)
            size_t remaining = mChunkSize;
            size_t available = mBuffer.size() - mOffset;
            if (available >= remaining) {
                // Complete chunk data available, save to mCurrentChunk
                mCurrentChunk.clear();
                mCurrentChunk.reserve(remaining);
                for (size_t i = 0; i < remaining; i++) {
                    mCurrentChunk.push_back(mBuffer[mOffset + i]);
                }
                consume(remaining);
                mState = READ_TRAILER;
            } else {
                // Not enough data yet
                return;
            }
            break;
        }
        case READ_TRAILER: {
            // Read trailing CRLF
            if (hasCRLF()) {
                consume(2);  // Consume CRLF
                // Chunk is now complete, add to mChunks
                mChunks.push_back(fl::move(mCurrentChunk));
                mCurrentChunk.clear();
                mState = READ_SIZE;
            } else {
                // Not enough data for CRLF
                return;
            }
            break;
        }
        case READ_FINAL_TRAILERS: {
            // A zero size alone is not a complete body. Consume trailer lines
            // through the terminating blank line, including across feeds.
            size_t end = mLineScan;
            while (end + 1 < mBuffer.size() && !(mBuffer[end] == '\r' && mBuffer[end + 1] == '\n')) ++end;
            if (end + 1 >= mBuffer.size()) { mLineScan = end; return; }
            bool blank = end == mOffset;
            consume(end + 2 - mOffset);
            if (blank) { mState = STATE_FINAL; return; }
            break;
        }
        case STATE_FINAL:
            // No more processing
            return;
        }
    }
}

bool ChunkedReader::hasChunk() const FL_NO_EXCEPT {
    return !mChunks.empty();
}

ChunkedReadResult ChunkedReader::readChunk(fl::span<u8> out) FL_NO_EXCEPT {
    using Status = ChunkedReadResult::Status;
    if (mChunks.empty()) {
        Status s = isFinal() ? Status::CHUNKED_FINAL : Status::CHUNKED_NO_DATA;
        return ChunkedReadResult(s, fl::span<const u8>());
    }
    const fl::vector<u8>& front = mChunks.front();
    if (out.size() < front.size()) {
        // Caller's buffer is too small
        return ChunkedReadResult(Status::CHUNKED_NO_DATA, fl::span<const u8>());
    }
    memcpy(out.data(), front.data(), front.size());
    fl::span<const u8> written(out.data(), front.size());
    mChunks.pop_front();
    return ChunkedReadResult(Status::CHUNKED_DATA, written);
}

size_t ChunkedReader::nextChunkSize() const FL_NO_EXCEPT {
    if (mChunks.empty()) {
        return 0;
    }
    return mChunks.front().size();
}

bool ChunkedReader::isFinal() const FL_NO_EXCEPT {
    return mState == STATE_FINAL;
}

bool ChunkedReader::hasError() const FL_NO_EXCEPT {
    return mHasError;
}

void ChunkedReader::reset() FL_NO_EXCEPT {
    mState = READ_SIZE;
    mBuffer.clear();
    mOffset = 0;
    mLineScan = 0;
    mChunkSize = 0;
    mBytesRead = 0;
    mHasError = false;
    mChunks.clear();
    mCurrentChunk.clear();
}

bool ChunkedReader::parseChunkSize(size_t& outSize) FL_NO_EXCEPT {
    // Find CRLF in buffer
    for (size_t i = mLineScan; i + 1 < mBuffer.size(); i++) {
        mLineScan = i + 1;
        if (mBuffer[i] == '\r' && mBuffer[i + 1] == '\n') {
            // Find optional ';' chunk-extension delimiter in O(i) without copying.
            size_t end = i;
            bool hasExt = false;
            for (size_t k = mOffset; k < i; k++) {
                if (mBuffer[k] == ';') {
                    end = k;
                    hasExt = true;
                    break;
                }
            }
            // Per RFC 9112 §7.1.1, BWS (SP/HTAB) is only permitted before ';'.
            if (hasExt) {
                while (end > mOffset && (mBuffer[end - 1] == ' ' || mBuffer[end - 1] == '\t')) {
                    end--;
                }
            }
            if (end == mOffset) {
                mHasError = true;
                return false;
            }

            // Strictly parse unsigned hex without overflow, sign, or trailing junk
            const size_t maxSize = (fl::numeric_limits<size_t>::max)();
            size_t parsedSize = 0;
            for (size_t j = mOffset; j < end; j++) {
                char c = static_cast<char>(mBuffer[j]);
                size_t digit = 0;
                if (c >= '0' && c <= '9') {
                    digit = static_cast<size_t>(c - '0');
                } else if (c >= 'a' && c <= 'f') {
                    digit = static_cast<size_t>(c - 'a') + 10;
                } else if (c >= 'A' && c <= 'F') {
                    digit = static_cast<size_t>(c - 'A') + 10;
                } else {
                    mHasError = true;
                    return false;
                }
                if (parsedSize > (maxSize - digit) / 16) {
                    mHasError = true;
                    return false;
                }
                parsedSize = parsedSize * 16 + digit;
            }
            outSize = parsedSize;

            // Consume size line + CRLF
            consume(i + 2 - mOffset);
            return true;
        }
    }
    // No CRLF found (incomplete line; retry on next feed)
    return false;
}

bool ChunkedReader::hasCRLF() const FL_NO_EXCEPT {
    return mBuffer.size() - mOffset >= 2 && mBuffer[mOffset] == '\r' && mBuffer[mOffset + 1] == '\n';
}

void ChunkedReader::consume(size_t n) FL_NO_EXCEPT {
    mOffset += n;
    mLineScan = mOffset;
}

// ChunkedWriter implementation

ChunkedWriter::ChunkedWriter() FL_NO_EXCEPT {
}

size_t ChunkedWriter::chunkOverhead(size_t dataLen) FL_NO_EXCEPT {
    // Overhead: hex-digits + "\r\n" + data + "\r\n"
    // Count hex digits needed
    char sizeHex[32];
    int hexLen = fl::snprintf(sizeHex, sizeof(sizeHex), "%zx", dataLen);
    return static_cast<size_t>(hexLen) + 2 + dataLen + 2; // hex + \r\n + data + \r\n
}

size_t ChunkedWriter::writeChunk(fl::span<const u8> data, fl::span<u8> out) FL_NO_EXCEPT {
    // Format: <size-hex>\r\n<data>\r\n
    char sizeHex[32];
    int hexLen = fl::snprintf(sizeHex, sizeof(sizeHex), "%zx\r\n", data.size());
    size_t totalNeeded = static_cast<size_t>(hexLen) + data.size() + 2;
    if (out.size() < totalNeeded) {
        return 0;
    }

    u8* dst = out.data();

    // Write size hex + CRLF
    memcpy(dst, sizeHex, static_cast<size_t>(hexLen));
    dst += hexLen;

    // Write data
    memcpy(dst, data.data(), data.size());
    dst += data.size();

    // Write trailing CRLF
    *dst++ = '\r';
    *dst++ = '\n';

    return totalNeeded;
}

size_t ChunkedWriter::writeFinal(fl::span<u8> out) FL_NO_EXCEPT {
    if (out.size() < FINAL_SIZE) {
        return 0;
    }
    // Final chunk: 0\r\n\r\n
    const char* finalStr = "0\r\n\r\n";
    memcpy(out.data(), finalStr, FINAL_SIZE);
    return FINAL_SIZE;
}

} // namespace http
} // namespace net
} // namespace fl
