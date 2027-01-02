// IWYU pragma: private
#pragma once
#include "platforms/is_platform.h"
#ifdef FASTLED_HAS_NETWORKING

#include "fl/stl/noexcept.h"
#include "platforms/stub/tls_stream.h"

#include "fl/stl/span.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/atomic.h"
#include "fl/stl/string.h"
#include "fl/stl/thread.h"
#if defined(FL_IS_STUB) && !defined(FL_IS_WIN)
#include "platforms/stub/openssl_loader.h"
#include <arpa/inet.h> // IWYU pragma: keep
#include <signal.h> // IWYU pragma: keep
#include <errno.h> // IWYU pragma: keep
#endif

namespace fl { namespace platforms {
#if defined(FL_IS_STUB) && !defined(FL_IS_WIN)
// Block SIGPIPE only on this thread and consume only a newly generated signal.
// No process-wide handler changes, including during OpenSSL socket writes.
class TlsSignalGuard {
public:
    TlsSignalGuard() FL_NO_EXCEPT {
        sigemptyset(&mSet);
        sigaddset(&mSet, SIGPIPE);
        sigset_t pending;
        sigpending(&pending);
        mPending = sigismember(&pending, SIGPIPE) == 1;
        mBlocked = pthread_sigmask(SIG_BLOCK, &mSet, &mOld) == 0;
    }
    ~TlsSignalGuard() FL_NO_EXCEPT {
        if (!mBlocked) return;
        if (!mPending) {
            sigset_t pending;
            sigpending(&pending);
            if (sigismember(&pending, SIGPIPE) == 1) {
                int signal = 0;
                sigwait(&mSet, &signal);
            }
        }
        pthread_sigmask(SIG_SETMASK, &mOld, nullptr);
    }
private:
    sigset_t mSet{}, mOld{};
    bool mPending = false, mBlocked = false;
};
#endif

// Host-only stream. -2 means WANT_READ or WANT_WRITE; -1 means a fatal error.
class TlsStreamImpl {
public:
    static constexpr int Again = -2;
    TlsStreamImpl() FL_NO_EXCEPT = default;
    TlsStreamImpl(const TlsStreamImpl&) = delete;
    TlsStreamImpl& operator=(const TlsStreamImpl&) = delete;
    ~TlsStreamImpl() FL_NO_EXCEPT {
#if defined(FL_IS_STUB) && !defined(FL_IS_WIN)
        if (mSsl) mApi->SSL_free(mSsl);
        if (mContext) mApi->SSL_CTX_free(mContext);
#endif
    }
    void begin(int fd, const fl::string& host, fl::shared_ptr<TlsStreamImpl> self) FL_NO_EXCEPT {
        // Loading a library and its trust store may touch slow storage. Keep
        // that work off update(), with ownership retained until it finishes.
#ifdef FL_NATIVE_TLS_TEST_CA
        if (FL_NATIVE_TLS_TEST_CA) mTestCa = FL_NATIVE_TLS_TEST_CA;
#endif
        fl::thread([self, fd, host]() {
            self->mStarted = self->start(fd, host.c_str());
            self->mReady.store(true);
        }).detach();
    }
    bool ready() const FL_NO_EXCEPT { return mReady.load(); }
    bool started() const FL_NO_EXCEPT { return mStarted; }
private:
    bool start(int fd, const char* host) FL_NO_EXCEPT {
#if defined(FL_IS_STUB) && !defined(FL_IS_WIN)
        // Retain the runtime for all streams, including asynchronous requests.
        // Repeated unloads are expensive under sanitizer instrumentation.
#ifdef FL_NATIVE_TLS_TEST_RUNTIME
        mApi = FL_NATIVE_TLS_TEST_RUNTIME;
#else
        static fl::shared_ptr<OpenSslLoader> api = fl::make_shared<OpenSslLoader>(); // okay static in header: shared process runtime
        mApi = api;
#endif
        if (!mApi || !mApi->ready()) return false;
        mContext = mApi->SSL_CTX_new(mApi->TLS_client_method());
        if (!mContext) { mError = "HTTPS context creation failed"; return false; }
        mApi->SSL_CTX_set_verify(mContext, 1, nullptr); // SSL_VERIFY_PEER
        if (mApi->SSL_CTX_ctrl(mContext, 123, 0x0303, nullptr) != 1) {
            mError = "HTTPS needs TLS 1.2 or newer"; return false;
        }
#ifdef FL_NATIVE_TLS_TEST_CA
        // Only in the test's separately compiled copy. A test CA replaces the
        // system store: loading that takes seconds under a sanitizer.
        const bool system_store = mTestCa.empty();
        if (!system_store && mApi->SSL_CTX_load_verify_locations(mContext, mTestCa.c_str(), nullptr) != 1) {
            mError = "HTTPS test CA could not be loaded"; return false;
        }
#else
        const bool system_store = true;
#endif
        if (system_store && mApi->SSL_CTX_set_default_verify_paths(mContext) != 1) {
            mError = "HTTPS CA store could not be loaded"; return false;
        }
        mSsl = mApi->SSL_new(mContext);
        if (!mSsl || mApi->SSL_set_fd(mSsl, fd) != 1) {
            mError = "HTTPS socket setup failed"; return false;
        }
        unsigned char address[16];
        const bool ip = inet_pton(AF_INET, host, address) == 1 || inet_pton(AF_INET6, host, address) == 1;
        const bool identity = ip
            ? mApi->X509_VERIFY_PARAM_set1_ip_asc(mApi->SSL_get0_param(mSsl), host) == 1
            : mApi->SSL_set1_host(mSsl, host) == 1 && mApi->SSL_ctrl(mSsl, 55, 0, const_cast<char*>(host)) == 1;
        if (!identity) { mError = "HTTPS host verification setup failed"; return false; }
        return true;
#else
        (void)fd; (void)host;
        return false;
#endif
    }
public:
    int handshake() FL_NO_EXCEPT {
#if defined(FL_IS_STUB) && !defined(FL_IS_WIN)
        TlsSignalGuard guard;
        mApi->ERR_clear_error();
        int result = mApi->SSL_connect(mSsl);
        return result == 1 ? 1 : failure(result, "HTTPS handshake failed");
#else
        return -1;
#endif
    }
    int read(fl::span<char> out) FL_NO_EXCEPT {
#if defined(FL_IS_STUB) && !defined(FL_IS_WIN)
        TlsSignalGuard guard;
        mApi->ERR_clear_error();
        int result = mApi->SSL_read(mSsl, out.data(), static_cast<fl::i32>(out.size()));
        return result > 0 ? result : failure(result, "HTTPS receive failed");
#else
        (void)out; return -1;
#endif
    }
    int write(fl::span<const char> data) FL_NO_EXCEPT {
#if defined(FL_IS_STUB) && !defined(FL_IS_WIN)
        TlsSignalGuard guard;
        mApi->ERR_clear_error();
        int result = mApi->SSL_write(mSsl, data.data(), static_cast<fl::i32>(data.size() > 0x7fffffffU ? 0x7fffffffU : data.size()));
        return result > 0 ? result : failure(result, "HTTPS send failed");
#else
        (void)data; return -1;
#endif
    }
    const char* error() const FL_NO_EXCEPT { return mError; }
private:
#ifdef FL_NATIVE_TLS_TEST_CA
    fl::string mTestCa;
#endif
    fl::atomic<bool> mReady{false};
    bool mStarted = false;
    const char* mError = "HTTPS needs OpenSSL, which was not found or lacks required symbols";
#if defined(FL_IS_STUB) && !defined(FL_IS_WIN)
    fl::shared_ptr<OpenSslLoader> mApi;
    // OpenSSL owns these opaque objects; this stream alone frees them.
    OpenSslLoader::CTX* mContext = nullptr;
    OpenSslLoader::SSL* mSsl = nullptr;
    int failure(int result, const char* step) FL_NO_EXCEPT {
        const int error = mApi->SSL_get_error(mSsl, result);
        if (error == 2 || error == 3) return Again; // WANT_READ / WANT_WRITE
        if (error == 6) return 0; // close_notify
        const long verify = mApi->SSL_get_verify_result(mSsl);
        mError = verify == 10 ? "HTTPS certificate expired" :
            verify == 62 || verify == 64 ? "HTTPS host mismatch" :
            verify != 0 ? "HTTPS certificate untrusted or CA store unavailable" : step;
        return -1;
    }
#endif
};
TlsStream::TlsStream() FL_NO_EXCEPT : mImpl(fl::make_shared<TlsStreamImpl>()) {}
TlsStream::~TlsStream() FL_NO_EXCEPT = default;
void TlsStream::begin(int fd, const fl::string& host) FL_NO_EXCEPT { if (mImpl) mImpl->begin(fd, host, mImpl); }
bool TlsStream::ready() const FL_NO_EXCEPT { return !mImpl || mImpl->ready(); }
bool TlsStream::started() const FL_NO_EXCEPT { return mImpl && mImpl->started(); }
int TlsStream::handshake() FL_NO_EXCEPT { return mImpl ? mImpl->handshake() : -1; }
int TlsStream::read(fl::span<char> out) FL_NO_EXCEPT { return mImpl ? mImpl->read(out) : -1; }
int TlsStream::write(fl::span<const char> data) FL_NO_EXCEPT { return mImpl ? mImpl->write(data) : -1; }
const char* TlsStream::error() const FL_NO_EXCEPT { return mImpl ? mImpl->error() : "HTTPS stream allocation failed"; }
} } // namespace fl::platforms

#endif // FASTLED_HAS_NETWORKING
