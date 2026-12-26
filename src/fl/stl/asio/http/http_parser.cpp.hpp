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

// Helper: Trim whitespace from string
fl::string http_parser_trim(const fl::string& str) FL_NO_EXCEPT {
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

bool isContentLength(const fl::string& name) FL_NO_EXCEPT {
    return toLower(name) == "content-length";
}
} // anonymous namespace

namespace detail {

bool readContentLength(const fl::string& value, fl::optional<size_t>& known) FL_NO_EXCEPT {
    if (value.empty()) return false;

    const size_t most = fl::numeric_limits<size_t>::max();
    size_t length = 0;
    for (size_t i = 0; i < value.size(); i++) {
        if (value[i] < '0' || value[i] > '9') return false;
        const size_t digit = static_cast<size_t>(value[i] - '0');
        if (length > (most - digit) / 10) return false;
        length = length * 10 + digit;
    }
    if (known.has_value() && known.value() != length) return false;

    known = length;
    return true;
}

bool readStatusCode(const fl::string& value, int& out) FL_NO_EXCEPT {
    if (value.size() != 3) return false;

    int code = 0;
    for (size_t i = 0; i < 3; i++) {
        if (value[i] < '0' || value[i] > '9') return false;
        code = code * 10 + (value[i] - '0');
    }
    out = code;
    return true;
}

} // namespace detail

//==============================================================================
// HttpRequestParser
//==============================================================================

HttpRequestParser::HttpRequestParser() FL_NO_EXCEPT
    : mState(READ_REQUEST_LINE)
    , mRequest(fl::make_shared<HttpRequest>())
    , mChunkedReader(fl::make_shared<net::http::ChunkedReader>())
    , mContentLength()
    , mIsChunked(false)
{
}

HttpRequestParser::~HttpRequestParser() FL_NO_EXCEPT = default;

void HttpRequestParser::feed(fl::span<const u8> data) FL_NO_EXCEPT {
    if (mState == INVALID) {
        return;
    }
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

                    if (transferEncoding.has_value() &&
                        toLower(transferEncoding.value()).find("chunked") != fl::string::npos) {
                        mIsChunked = true;
                        mState = READ_BODY;
                    } else if (mContentLength.has_value()) {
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
            case INVALID:
                // Nothing to do
                break;
        }
    }
}

bool HttpRequestParser::isComplete() const FL_NO_EXCEPT {
    return mState == COMPLETE;
}

HttpRequestPtrConst HttpRequestParser::getRequest() FL_NO_EXCEPT {
    if (mState != COMPLETE) {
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
    mContentLength = fl::nullopt;
    mIsChunked = false;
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

        // Extract header line
        fl::string line(reinterpret_cast<const char*>(mBuffer.data()), crlfPos.value()); // ok reinterpret cast
        consume(crlfPos.value() + 2);  // +2 for CRLF

        // Parse: "Name: Value"
        size_t colonPos = line.find(':');
        if (colonPos == fl::string::npos) {
            continue;  // Skip invalid header
        }

        fl::string name = http_parser_trim(line.substr(0, colonPos));
        fl::string value = http_parser_trim(line.substr(colonPos + 1));

        if (isContentLength(name) && !detail::readContentLength(value, mContentLength)) {
            refuse();
            return false;
        }
        req().headers[name] = value;
    }
}

void HttpRequestParser::refuse() FL_NO_EXCEPT {
    mState = INVALID;
    mBuffer.clear();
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

        // Check if final chunk received
        if (mChunkedReader->isFinal()) {
            mState = COMPLETE;
        } else if (mChunkedReader->isInvalid()) {
            refuse();
        }
    } else {
        // Read Content-Length bytes
        const size_t length = mContentLength.value_or(0);
        if (mBuffer.size() >= length) {
            req().body.insert(req().body.end(),
                              mBuffer.begin(),
                              mBuffer.begin() + length);
            consume(length);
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
    , mContentLength()
    , mIsChunked(false)
{
}

HttpResponseParser::~HttpResponseParser() FL_NO_EXCEPT = default;

void HttpResponseParser::feed(fl::span<const u8> data) FL_NO_EXCEPT {
    if (mState == INVALID) {
        return;
    }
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

                    if (transferEncoding.has_value() &&
                        toLower(transferEncoding.value()).find("chunked") != fl::string::npos) {
                        mIsChunked = true;
                        mState = READ_BODY;
                    } else if (mContentLength.has_value()) {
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
            case INVALID:
                // Nothing to do
                break;
        }
    }
}

bool HttpResponseParser::isComplete() const FL_NO_EXCEPT {
    return mState == COMPLETE;
}

HttpResponsePtrConst HttpResponseParser::getResponse() FL_NO_EXCEPT {
    if (mState != COMPLETE) {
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
    mContentLength = fl::nullopt;
    mIsChunked = false;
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
    fl::string statusStr = line.substr(versionEnd + 1, statusEnd - versionEnd - 1);

    if (!detail::readStatusCode(statusStr, resp().statusCode)) {
        refuse();
        return false;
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

        // Extract header line
        fl::string line(reinterpret_cast<const char*>(mBuffer.data()), crlfPos.value()); // ok reinterpret cast
        consume(crlfPos.value() + 2);  // +2 for CRLF

        // Parse: "Name: Value"
        size_t colonPos = line.find(':');
        if (colonPos == fl::string::npos) {
            continue;  // Skip invalid header
        }

        fl::string name = http_parser_trim(line.substr(0, colonPos));
        fl::string value = http_parser_trim(line.substr(colonPos + 1));

        if (isContentLength(name) && !detail::readContentLength(value, mContentLength)) {
            refuse();
            return false;
        }
        resp().headers[name] = value;
    }
}

void HttpResponseParser::refuse() FL_NO_EXCEPT {
    mState = INVALID;
    mBuffer.clear();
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

        // Check if final chunk received
        if (mChunkedReader->isFinal()) {
            mState = COMPLETE;
        } else if (mChunkedReader->isInvalid()) {
            refuse();
        }
    } else {
        // Read Content-Length bytes
        const size_t length = mContentLength.value_or(0);
        if (mBuffer.size() >= length) {
            resp().body.insert(resp().body.end(),
                               mBuffer.begin(),
                               mBuffer.begin() + length);
            consume(length);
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
