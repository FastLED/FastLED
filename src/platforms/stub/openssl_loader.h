// IWYU pragma: private
#pragma once
#include "platforms/is_platform.h"
#ifdef FASTLED_HAS_NETWORKING

#include "fl/stl/noexcept.h"

#if defined(FL_IS_STUB) && !defined(FL_IS_WIN)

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

    OpenSslLoader() FL_NO_EXCEPT;
    ~OpenSslLoader() FL_NO_EXCEPT;
    bool ready() const FL_NO_EXCEPT;
    OpenSslLoader(const OpenSslLoader&) = delete;
    OpenSslLoader& operator=(const OpenSslLoader&) = delete;
private:
    // Sole ownership; no handle escapes the loader and streams retain it.
    void* mLibrary = nullptr;
    bool mReady = false;
};
} } // namespace fl::platforms
#endif

#endif // FASTLED_HAS_NETWORKING
