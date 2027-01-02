// IWYU pragma: private
#pragma once
#include "platforms/is_platform.h"
#ifdef FASTLED_HAS_NETWORKING
#include "platforms/stub/openssl_loader.h"
#if defined(FL_IS_STUB) && !defined(FL_IS_WIN)
#include <dlfcn.h> // IWYU pragma: keep
namespace fl { namespace platforms {
OpenSslLoader::OpenSslLoader() FL_NO_EXCEPT {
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
OpenSslLoader::~OpenSslLoader() FL_NO_EXCEPT { if (mLibrary) dlclose(mLibrary); }
bool OpenSslLoader::ready() const FL_NO_EXCEPT { return mReady; }

} } // namespace fl::platforms
#endif
#endif // FASTLED_HAS_NETWORKING
