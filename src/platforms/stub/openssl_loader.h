#pragma once
#include "fl/stl/noexcept.h"

#include "platforms/is_platform.h"
#if defined(FL_IS_STUB) && !defined(FL_IS_WIN)
#include <dlfcn.h> // IWYU pragma: keep

namespace fl { namespace platforms {
// Opaque OpenSSL handles keep its headers and libraries out of the build.
struct ssl_st;
struct ssl_ctx_st;
struct ssl_method_st;
struct x509_verify_param_st;
struct x509_store_ctx_st;
class OpenSslLoader {
public:
    using SSL = ssl_st;
    using CTX = ssl_ctx_st;
    using Method = ssl_method_st;
    using Param = x509_verify_param_st;
    const Method* (*TLS_client_method)() = nullptr;
    CTX* (*SSL_CTX_new)(const Method*) = nullptr;
    void (*SSL_CTX_free)(CTX*) = nullptr;
    long (*SSL_CTX_ctrl)(CTX*, int, long, void*) = nullptr;
    void (*SSL_CTX_set_verify)(CTX*, int, int (*)(int, x509_store_ctx_st*)) = nullptr;
    int (*SSL_CTX_set_default_verify_paths)(CTX*) = nullptr;
    int (*SSL_CTX_load_verify_locations)(CTX*, const char*, const char*) = nullptr;
    SSL* (*SSL_new)(CTX*) = nullptr;
    void (*SSL_free)(SSL*) = nullptr;
    int (*SSL_set_fd)(SSL*, int) = nullptr;
    long (*SSL_ctrl)(SSL*, int, long, void*) = nullptr;
    int (*SSL_set1_host)(SSL*, const char*) = nullptr;
    Param* (*SSL_get0_param)(SSL*) = nullptr;
    int (*X509_VERIFY_PARAM_set1_ip_asc)(Param*, const char*) = nullptr;
    int (*SSL_connect)(SSL*) = nullptr;
    int (*SSL_get_error)(const SSL*, int) = nullptr;
    long (*SSL_get_verify_result)(const SSL*) = nullptr;
    int (*SSL_read)(SSL*, void*, int) = nullptr;
    int (*SSL_write)(SSL*, const void*, int) = nullptr;
    void (*ERR_clear_error)() = nullptr;

    OpenSslLoader() FL_NO_EXCEPT {
        const char* names[] = {
#ifdef __APPLE__
            "/opt/homebrew/opt/openssl@3/lib/libssl.3.dylib",
            "/usr/local/opt/openssl@3/lib/libssl.3.dylib",
            "/opt/local/lib/libssl.3.dylib", "libssl.3.dylib",
#else
            "libssl.so.3", "libssl.so.1.1",
#endif
        };
        for (const char* name : names) {
#ifdef FL_NATIVE_TLS_TEST_LIBRARY
            mLibrary = FL_NATIVE_TLS_TEST_LIBRARY(name);
#else
            mLibrary = dlopen(name, RTLD_NOW | RTLD_LOCAL);
#endif
            if (mLibrary) break;
        }
        if (!mLibrary) return;
#ifdef FL_NATIVE_TLS_TEST_SYMBOL
#define FL_SSL_LOOKUP(name) FL_NATIVE_TLS_TEST_SYMBOL(mLibrary, name)
#else
#define FL_SSL_LOOKUP(name) dlsym(mLibrary, name)
#endif
#define FL_SSL_LOAD(name) name = reinterpret_cast<decltype(name)>(FL_SSL_LOOKUP(#name)); if (!name) return // ok reinterpret cast: POSIX dlsym function pointer ABI
        FL_SSL_LOAD(TLS_client_method);
        FL_SSL_LOAD(SSL_CTX_new);
        FL_SSL_LOAD(SSL_CTX_free);
        FL_SSL_LOAD(SSL_CTX_ctrl);
        FL_SSL_LOAD(SSL_CTX_set_verify);
        FL_SSL_LOAD(SSL_CTX_set_default_verify_paths);
        FL_SSL_LOAD(SSL_CTX_load_verify_locations);
        FL_SSL_LOAD(SSL_new);
        FL_SSL_LOAD(SSL_free);
        FL_SSL_LOAD(SSL_set_fd);
        FL_SSL_LOAD(SSL_ctrl);
        FL_SSL_LOAD(SSL_set1_host);
        FL_SSL_LOAD(SSL_get0_param);
        FL_SSL_LOAD(X509_VERIFY_PARAM_set1_ip_asc);
        FL_SSL_LOAD(SSL_connect);
        FL_SSL_LOAD(SSL_get_error);
        FL_SSL_LOAD(SSL_get_verify_result);
        FL_SSL_LOAD(SSL_read);
        FL_SSL_LOAD(SSL_write);
        FL_SSL_LOAD(ERR_clear_error);
#undef FL_SSL_LOAD
#undef FL_SSL_LOOKUP
        mReady = true;
    }
    ~OpenSslLoader() FL_NO_EXCEPT { if (mLibrary) dlclose(mLibrary); }
    bool ready() const FL_NO_EXCEPT { return mReady; }
    OpenSslLoader(const OpenSslLoader&) = delete;
    OpenSslLoader& operator=(const OpenSslLoader&) = delete;
private:
    // Sole ownership; no handle escapes the loader and streams retain it.
    void* mLibrary = nullptr;
    bool mReady = false;
};
} } // namespace fl::platforms
#endif
