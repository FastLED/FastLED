#pragma once
#include "fl/net/http/fetch.h"
const char* native_tls_test_ca();
void* native_tls_test_library(const char* name);
void* native_tls_test_symbol(void* library, const char* name);
#define FL_NATIVE_TLS_TEST_CA native_tls_test_ca()
#define FL_NATIVE_TLS_TEST_LIBRARY native_tls_test_library
#define FL_NATIVE_TLS_TEST_SYMBOL native_tls_test_symbol
#define FetchRequest TestFetchRequest
#define build_http_request test_build_http_request
#define TlsStream TestTlsStream
#define TlsStreamImpl TestTlsStreamImpl
#define TlsSignalGuard TestTlsSignalGuard
#define OpenSslLoader TestOpenSslLoader
#include "fl/net/http/fetch_request.h"
#include "platforms/stub/openssl_loader.h" // ok platform headers // IWYU pragma: keep

fl::shared_ptr<fl::platforms::TestOpenSslLoader> native_tls_test_runtime();
#define FL_NATIVE_TLS_TEST_RUNTIME native_tls_test_runtime()
