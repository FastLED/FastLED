#pragma once

#include "fl/stl/asio/http/http_parser.h"
// IWYU pragma: begin_keep
#include "fl/net/http/chunked_encoding.h"  // Full type for shared_ptr<ChunkedReader>
// IWYU pragma: end_keep
#include "fl/stl/algorithm.h"
#include "fl/stl/cstring.h"
#include "fl/stl/cctype.h"
#include "fl/stl/limits.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/string_view.h"
namespace fl {
namespace {

// Helper: Convert string to lowercase
fl::string toLower(const fl::string& str) FL_NO_EXCEPT {
    fl::string result = str;
    for (size_t i = 0; i < result.size(); i++) {
        result[i] = fl::tolower(result[i]);
    }
    return result;
}

// Compare without allocating a lowercased copy of every header name.
bool isContentLength(fl::string_view name) FL_NO_EXCEPT {
    constexpr char field[] = "content-length";
    if (name.size() != sizeof(field) - 1) return false;
    for (size_t i = 0; i < name.size(); ++i) {
        if (fl::tolower(name[i]) != field[i]) return false;
    }
    return true;
}

// Helper: Trim whitespace from string
fl::string_view http_parser_trim(fl::string_view str) FL_NO_EXCEPT {
    if (str.empty()) return str;

    size_t start = 0;
    while (start < str.size() && fl::isspace(str[start])) {
        start++;
    }

    size_t end = str.size();
    while (end > start && fl::isspace(str[end - 1])) {
        end--;
    }

    return str.substr(start, end - start);
}

// Helper: Strictly parse unsigned decimal Content-Length without overflow.
// Bounded to min(size_t::max, u32::max) so 2^32+5 is refused consistently on
// both 32-bit MCUs and 64-bit hosts instead of waiting for a 4 GiB body.
bool parseSizeStrict(const fl::string& str, size_t& out) FL_NO_EXCEPT {
    if (str.empty()) return false;

    const size_t sizeMax = (fl::numeric_limits<size_t>::max)();
    const size_t u32Max = static_cast<size_t>((fl::numeric_limits<u32>::max)());
    const size_t maxVal = sizeMax < u32Max ? sizeMax : u32Max;
    size_t value = 0;
    for (size_t i = 0; i < str.size(); i++) {
        char c = str[i];
        if (c < '0' || c > '9') {
            return false;
        }
        size_t digit = static_cast<size_t>(c - '0');
        if (value > (maxVal - digit) / 10) {
            return false;
        }
        value = value * 10 + digit;
    }

    out = value;
    return true;
}

// Helper: Strictly parse 3-digit HTTP status code (100..599)
bool parseStatusCodeStrict(fl::string_view str, int& out) FL_NO_EXCEPT {
    if (str.size() != 3) return false;

    int value = 0;
    for (size_t i = 0; i < 3; i++) {
        char c = str[i];
        if (c < '0' || c > '9') {
            return false;
        }
        value = value * 10 + (c - '0');
    }

    if (value < 100 || value > 599) {
        return false;
    }

    out = value;
    return true;
}
} // anonymous namespace

//==============================================================================
// HttpRequestParser
//==============================================================================

HttpRequestParser::HttpRequestParser() FL_NO_EXCEPT
    : mState(READ_REQUEST_LINE)
    , mRequest(fl::make_shared<HttpRequest>())
    , mChunkedReader(fl::make_shared<net::http::ChunkedReader>())
    , mContentLength(0)
    , mIsChunked(false)
    , mHasContentLength(false)
    , mInvalidContentLength(false)
    , mHasError(false)
{
}

HttpRequestParser::~HttpRequestParser() FL_NO_EXCEPT = default;

void HttpRequestParser::feed(fl::span<const u8> data) FL_NO_EXCEPT {
    mBuffer.insert(mBuffer.end(), data.begin(), data.end());

    // State machine: parse incrementally
    bool progress = true;
    while (progress && mState != COMPLETE) {
        progress = false;

        switch (mState) {
            case READ_REQUEST_LINE:

                if (parseRequestLine()) {

                    mState = READ_HEADERS;
                    progress = true;
                }
                break;

            case READ_HEADERS:

                if (parseHeaders()) {

                    // Check if body is expected
                    auto transferEncoding = getHeader("Transfer-Encoding");
                    const bool hasChunkedTE = transferEncoding.has_value() &&
                        toLower(transferEncoding.value()).find("chunked") != fl::string::npos;

                    if (mInvalidContentLength || (mHasContentLength && transferEncoding.has_value())) {
                        // RFC 9112 §6.3 rule 3: reject ambiguous Content-Length + Transfer-Encoding
                        mContentLength = 0;
                        mIsChunked = false;
                        mHasError = true;
                        mState = COMPLETE;
                    } else if (hasChunkedTE) {
                        mIsChunked = true;
                        mState = READ_BODY;
                    } else if (mHasContentLength) {
                        mState = READ_BODY;
                    } else {
                        // No body
                        mState = COMPLETE;
                    }
                    progress = true;
                }
                break;

            case READ_BODY:

                parseBody();
                // parseBody() will set mState to COMPLETE when done
                // Continue processing if state changed to COMPLETE
                if (mState == COMPLETE) {

                    progress = true;
                }
                break;

            case COMPLETE:
                // Nothing to do
                break;
        }
    }
}

bool HttpRequestParser::isComplete() const FL_NO_EXCEPT {
    return mState == COMPLETE;
}

bool HttpRequestParser::hasError() const FL_NO_EXCEPT {
    return mHasError;
}

HttpRequestPtrConst HttpRequestParser::getRequest() FL_NO_EXCEPT {
    if (mState != COMPLETE) {
        return HttpRequestPtr();
    }
    if (mHasError) {
        reset();
        return HttpRequestPtr();
    }

    // Hand off the shared_ptr (zero-copy) and allocate a fresh one for next parse
    HttpRequestPtr result = mRequest;
    reset();
    return result;
}

void HttpRequestParser::reset() FL_NO_EXCEPT {
    mState = READ_REQUEST_LINE;
    mBuffer.clear();
    mRequest = fl::make_shared<HttpRequest>();
    mChunkedReader->reset();
    mContentLength = 0;
    mIsChunked = false;
    mHasContentLength = false;
    mInvalidContentLength = false;
    mHasError = false;
}

bool HttpRequestParser::parseRequestLine() FL_NO_EXCEPT {
    auto crlfPos = findCRLF();
    if (!crlfPos.has_value()) {
        return false;  // Need more data
    }

    // Extract request line
    fl::string line(reinterpret_cast<const char*>(mBuffer.data()), crlfPos.value()); // ok reinterpret cast

    consume(crlfPos.value() + 2);  // +2 for CRLF

    // Parse: "METHOD URI VERSION"
    size_t methodEnd = line.find(' ');
    if (methodEnd == fl::string::npos) {
        return false;  // Invalid format
    }

    size_t uriEnd = line.find(' ', methodEnd + 1);
    if (uriEnd == fl::string::npos) {
        return false;  // Invalid format
    }

    req().method = line.substr(0, methodEnd);
    req().uri = line.substr(methodEnd + 1, uriEnd - methodEnd - 1);
    req().version = line.substr(uriEnd + 1);

    return true;
}

bool HttpRequestParser::parseHeaders() FL_NO_EXCEPT {
    while (true) {
        auto crlfPos = findCRLF();
        if (!crlfPos.has_value()) {
            return false;  // Need more data
        }

        // Check for empty line (end of headers)
        if (crlfPos.value() == 0) {
            consume(2);  // Consume final CRLF
            return true;
        }

        // Borrow the line until both fields have been copied out of mBuffer.
        const fl::string_view line(reinterpret_cast<const char*>(mBuffer.data()), crlfPos.value()); // ok reinterpret cast
        const size_t colonPos = line.find(':');
        if (colonPos == fl::string_view::npos) {
            consume(line.size() + 2);
            continue;  // Skip invalid header
        }

        fl::string name(http_parser_trim(line.substr(0, colonPos)));
        fl::string value(http_parser_trim(line.substr(colonPos + 1)));
        consume(line.size() + 2);

        if (isContentLength(name)) {
            size_t parsedLen = 0;
            if (!parseSizeStrict(value, parsedLen) ||
                (mHasContentLength && parsedLen != mContentLength)) {
                mInvalidContentLength = true;
            } else {
                mHasContentLength = true;
                mContentLength = parsedLen;
            }
        }

        if (!req().headers.try_set(name, fl::move(value))) {
            mHasError = true;
            mState = COMPLETE;
            return false;
        }
    }
}

void HttpRequestParser::parseBody() FL_NO_EXCEPT {
    if (mIsChunked) {
        // Feed buffer to chunked reader
        if (!mBuffer.empty()) {
            mChunkedReader->feed(mBuffer);
            mBuffer.clear();
        }

        // Read all available chunks
        while (mChunkedReader->hasChunk()) {
            size_t chunkSz = mChunkedReader->nextChunkSize();
            size_t offset = req().body.size();
            req().body.resize(offset + chunkSz);
            auto result = mChunkedReader->readChunk(
                fl::span<u8>(req().body.data() + offset, chunkSz));
            (void)result;
        }

        // Check if chunk size parsing failed or final chunk received
        if (mChunkedReader->hasError()) {
            mHasError = true;
            mState = COMPLETE;
            return;
        }
        if (mChunkedReader->isFinal()) {
            mState = COMPLETE;
        }
    } else {
        // Read Content-Length bytes
        if (mBuffer.size() >= mContentLength) {
            req().body.insert(req().body.end(),
                              mBuffer.begin(),
                              mBuffer.begin() + mContentLength);
            consume(mContentLength);
            mState = COMPLETE;
        }
    }
}

fl::optional<size_t> HttpRequestParser::findCRLF() const FL_NO_EXCEPT {
    for (size_t i = 0; i + 1 < mBuffer.size(); i++) {
        if (mBuffer[i] == '\r' && mBuffer[i + 1] == '\n') {
            return i;
        }
    }
    return fl::nullopt;
}

void HttpRequestParser::consume(size_t n) FL_NO_EXCEPT {
    if (n >= mBuffer.size()) {
        mBuffer.clear();
    } else {
        // Work around fl::vector::erase() issue by copying remaining data
        fl::vector<u8> remaining(mBuffer.begin() + n, mBuffer.end());
        mBuffer = remaining;
    }
}

fl::optional<fl::string> HttpRequestParser::getHeader(const char* name) const FL_NO_EXCEPT {
    fl::string lowerName = toLower(name);

    for (const auto& pair : req().headers) {
        if (toLower(pair.first) == lowerName) {
            return pair.second;
        }
    }

    return fl::nullopt;
}

//==============================================================================
// HttpResponseParser
//==============================================================================

HttpResponseParser::HttpResponseParser() FL_NO_EXCEPT
    : mState(READ_STATUS_LINE)
    , mResponse(fl::make_shared<HttpResponse>())
    , mChunkedReader(fl::make_shared<net::http::ChunkedReader>())
    , mContentLength(0)
    , mIsChunked(false)
    , mHasContentLength(false)
    , mInvalidContentLength(false)
    , mHasError(false)
{
}

HttpResponseParser::~HttpResponseParser() FL_NO_EXCEPT = default;

void HttpResponseParser::feed(fl::span<const u8> data) FL_NO_EXCEPT {
    mBuffer.insert(mBuffer.end(), data.begin(), data.end());

    // State machine: parse incrementally
    bool progress = true;
    while (progress && mState != COMPLETE) {
        progress = false;

        switch (mState) {
            case READ_STATUS_LINE:

                if (parseStatusLine()) {

                    mState = READ_HEADERS;
                    progress = true;
                }
                break;

            case READ_HEADERS:

                if (parseHeaders()) {

                    // Check if body is expected
                    auto transferEncoding = getHeader("Transfer-Encoding");
                    const bool hasChunkedTE = transferEncoding.has_value() &&
                        toLower(transferEncoding.value()).find("chunked") != fl::string::npos;

                    if (mInvalidContentLength || (mHasContentLength && transferEncoding.has_value())) {
                        // RFC 9112 §6.3 rule 3: reject ambiguous Content-Length + Transfer-Encoding
                        mContentLength = 0;
                        mIsChunked = false;
                        mHasError = true;
                        mState = COMPLETE;
                    } else if (hasChunkedTE) {
                        mIsChunked = true;
                        mState = READ_BODY;
                    } else if (mHasContentLength) {
                        mState = READ_BODY;
                    } else {
                        // No body
                        mState = COMPLETE;
                    }
                    progress = true;
                }
                break;

            case READ_BODY:

                parseBody();
                // parseBody() will set mState to COMPLETE when done
                // Continue processing if state changed to COMPLETE
                if (mState == COMPLETE) {

                    progress = true;
                }
                break;

            case COMPLETE:
                // Nothing to do
                break;
        }
    }
}

bool HttpResponseParser::isComplete() const FL_NO_EXCEPT {
    return mState == COMPLETE;
}

bool HttpResponseParser::hasError() const FL_NO_EXCEPT {
    return mHasError;
}

HttpResponsePtrConst HttpResponseParser::getResponse() FL_NO_EXCEPT {
    if (mState != COMPLETE) {
        return HttpResponsePtr();
    }
    if (mHasError) {
        reset();
        return HttpResponsePtr();
    }

    // Hand off the shared_ptr (zero-copy) and allocate a fresh one for next parse
    HttpResponsePtr result = mResponse;
    reset();
    return result;
}

void HttpResponseParser::reset() FL_NO_EXCEPT {
    mState = READ_STATUS_LINE;
    mBuffer.clear();
    mResponse = fl::make_shared<HttpResponse>();
    mChunkedReader->reset();
    mContentLength = 0;
    mIsChunked = false;
    mHasContentLength = false;
    mInvalidContentLength = false;
    mHasError = false;
}

bool HttpResponseParser::parseStatusLine() FL_NO_EXCEPT {
    auto crlfPos = findCRLF();
    if (!crlfPos.has_value()) {
        return false;  // Need more data
    }

    // Extract status line
    fl::string line(reinterpret_cast<const char*>(mBuffer.data()), crlfPos.value()); // ok reinterpret cast
    consume(crlfPos.value() + 2);  // +2 for CRLF

    // Parse: "VERSION STATUS_CODE REASON_PHRASE"
    size_t versionEnd = line.find(' ');
    if (versionEnd == fl::string::npos) {
        return false;  // Invalid format
    }

    size_t statusEnd = line.find(' ', versionEnd + 1);
    if (statusEnd == fl::string::npos) {
        // No reason phrase (optional in HTTP/1.1)
        statusEnd = line.size();
    }

    resp().version = line.substr(0, versionEnd);
    const auto statusStr = fl::string_view(line).substr(
        versionEnd + 1, statusEnd - versionEnd - 1);

    if (!parseStatusCodeStrict(statusStr, resp().statusCode)) {
        resp().statusCode = 0;
        mHasError = true;
        mState = COMPLETE;
        return false;  // Invalid status code
    }

    if (statusEnd < line.size()) {
        resp().reasonPhrase = line.substr(statusEnd + 1);
    }

    return true;
}

bool HttpResponseParser::parseHeaders() FL_NO_EXCEPT {
    while (true) {
        auto crlfPos = findCRLF();
        if (!crlfPos.has_value()) {
            return false;  // Need more data
        }

        // Check for empty line (end of headers)
        if (crlfPos.value() == 0) {
            consume(2);  // Consume final CRLF
            return true;
        }

        // Borrow the line until both fields have been copied out of mBuffer.
        const fl::string_view line(reinterpret_cast<const char*>(mBuffer.data()), crlfPos.value()); // ok reinterpret cast
        const size_t colonPos = line.find(':');
        if (colonPos == fl::string_view::npos) {
            consume(line.size() + 2);
            continue;  // Skip invalid header
        }

        fl::string name(http_parser_trim(line.substr(0, colonPos)));
        fl::string value(http_parser_trim(line.substr(colonPos + 1)));
        consume(line.size() + 2);

        if (isContentLength(name)) {
            size_t parsedLen = 0;
            if (!parseSizeStrict(value, parsedLen) ||
                (mHasContentLength && parsedLen != mContentLength)) {
                mInvalidContentLength = true;
            } else {
                mHasContentLength = true;
                mContentLength = parsedLen;
            }
        }

        if (!resp().headers.try_set(name, fl::move(value))) {
            mHasError = true;
            mState = COMPLETE;
            return false;
        }
    }
}

void HttpResponseParser::parseBody() FL_NO_EXCEPT {
    if (mIsChunked) {
        // Feed buffer to chunked reader
        if (!mBuffer.empty()) {
            mChunkedReader->feed(mBuffer);
            mBuffer.clear();
        }

        // Read all available chunks
        while (mChunkedReader->hasChunk()) {
            size_t chunkSz = mChunkedReader->nextChunkSize();
            size_t offset = resp().body.size();
            resp().body.resize(offset + chunkSz);
            auto result = mChunkedReader->readChunk(
                fl::span<u8>(resp().body.data() + offset, chunkSz));
            (void)result;
        }

        // Check if chunk size parsing failed or final chunk received
        if (mChunkedReader->hasError()) {
            mHasError = true;
            mState = COMPLETE;
            return;
        }
        if (mChunkedReader->isFinal()) {
            mState = COMPLETE;
        }
    } else {
        // Read Content-Length bytes
        if (mBuffer.size() >= mContentLength) {
            resp().body.insert(resp().body.end(),
                               mBuffer.begin(),
                               mBuffer.begin() + mContentLength);
            consume(mContentLength);
            mState = COMPLETE;
        }
    }
}

fl::optional<size_t> HttpResponseParser::findCRLF() const FL_NO_EXCEPT {
    for (size_t i = 0; i + 1 < mBuffer.size(); i++) {
        if (mBuffer[i] == '\r' && mBuffer[i + 1] == '\n') {
            return i;
        }
    }
    return fl::nullopt;
}

void HttpResponseParser::consume(size_t n) FL_NO_EXCEPT {
    if (n >= mBuffer.size()) {
        mBuffer.clear();
    } else {
        // Work around fl::vector::erase() issue by copying remaining data
        fl::vector<u8> remaining(mBuffer.begin() + n, mBuffer.end());
        mBuffer = remaining;
    }
}

fl::optional<fl::string> HttpResponseParser::getHeader(const char* name) const FL_NO_EXCEPT {
    fl::string lowerName = toLower(name);

    for (const auto& pair : resp().headers) {
        if (toLower(pair.first) == lowerName) {
            return pair.second;
        }
    }

    return fl::nullopt;
}

} // namespace fl
