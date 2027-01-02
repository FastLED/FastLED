// Offline native HTTPS regression tests.
// ok standalone: exercises the host fetch transport.
#include "test.h"
#include "platforms/is_platform.h"
#if !defined(FL_IS_WIN) && !defined(FL_IS_WASM)
#include "tests/shared/native_tls_test.h"
#undef FetchRequest
#undef build_http_request
#undef TlsStream
#undef TlsStreamImpl
#undef TlsSignalGuard
#undef OpenSslLoader
#undef FL_NATIVE_TLS_TEST_CA
#undef FL_NATIVE_TLS_TEST_LIBRARY
#undef FL_NATIVE_TLS_TEST_SYMBOL
#undef FL_NATIVE_TLS_TEST_RUNTIME
#include "fl/stl/chrono.h"
#include "fl/stl/malloc.h"
#include "platforms/stub/host_resolver.h"
#include "fl/stl/thread.h"
#include "fl/stl/string.h"
#include <fstream> // ok include: host fixture port file
#include <iostream> // ok include: explicit skip and diagnostics
#include "fl/stl/cstdlib.h"
#include <dlfcn.h>
#include <glob.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
const char* testCa = nullptr;
bool missingLibrary = false;
bool missingSymbol = false;
}
const char* native_tls_test_ca() { return testCa; }
void* native_tls_test_library(const char* name) {
    if (missingLibrary) return nullptr;
    void* library = dlopen(name, RTLD_NOW | RTLD_LOCAL);
    if (library) return library;
    glob_t paths{};
    const char* pattern = fl::string(name) == "libssl.so.1.1"
        ? "/nix/store/*openssl*/lib/libssl.so.1.1"
        : "/nix/store/*openssl*/lib/libssl.so.3";
    if (glob(pattern, 0, nullptr, &paths) == 0) {
        for (size_t i = 0; i < paths.gl_pathc && !library; ++i)
            library = dlopen(paths.gl_pathv[i], RTLD_NOW | RTLD_LOCAL);
    }
    globfree(&paths);
    return library;
}

void* native_tls_test_symbol(void* library, const char* name) {
    if (missingSymbol && fl::string(name) == "SSL_set1_host") return nullptr;
    return dlsym(library, name);
}
fl::shared_ptr<fl::platforms::TestOpenSslLoader> native_tls_test_runtime() {
    if (missingLibrary) return nullptr;
    if (missingSymbol) return fl::make_shared<fl::platforms::TestOpenSslLoader>();
    static auto runtime = fl::make_shared<fl::platforms::TestOpenSslLoader>();
    return runtime;
}

FL_TEST_FILE(FL_FILEPATH) {
namespace {
// CI has OpenSSL and the fixture's Python package. A skip there means the
// HTTPS checks stopped running, so it must not pass.
bool skipIsFailure() { return fl::getenv("CI") != nullptr; }

FL_TEST_CASE("native HTTPS offline security and framing") {
    struct PipeSignal {
        struct sigaction previous{};
        PipeSignal() {
            struct sigaction action{};
            action.sa_handler = SIG_DFL;
            sigemptyset(&action.sa_mask);
            sigaction(SIGPIPE, &action, &previous);
        }
        ~PipeSignal() { sigaction(SIGPIPE, &previous, nullptr); }
    } pipeSignal;
    char directory[] = "/tmp/fastled-tls-XXXXXX";
    FL_REQUIRE_NE(mkdtemp(directory), nullptr);
    const pid_t child = fork();
    FL_REQUIRE_GE(child, 0);
    if (child == 0) {
        execlp("uv", "uv", "run", "python", "tests/unit/fl/net/http/data/tls_server.py", directory, static_cast<char*>(nullptr));
        _exit(127);
    }
    struct StopServer {
        pid_t pid;
        ~StopServer() {
            kill(pid, SIGTERM);
            for (int attempt = 0; attempt < 100; ++attempt) {
                if (waitpid(pid, nullptr, WNOHANG) == pid) return;
                fl::this_thread::sleep_for(fl::chrono::milliseconds(10)); // ok sleep for: bounded child shutdown
            }
            kill(pid, SIGKILL);
            waitpid(pid, nullptr, 0);
        }
    } stop{child};
    const fl::string root(directory);
    // "untrusted" goes through the system store. The real one holds over 100
    // certificates, which took more than 15 s under ASAN on a busy CI host.
    FL_REQUIRE_EQ(setenv("SSL_CERT_FILE", (root + "/system.pem").c_str(), 1), 0);
    FL_REQUIRE_EQ(setenv("SSL_CERT_DIR", directory, 1), 0);
    auto available = native_tls_test_runtime();
    if (!available->ready()) {
        std::cout << "SKIP: native HTTPS needs OpenSSL 3 or 1.1 with all required TLS symbols; no usable runtime was found" << std::endl; // okay std namespace: explicit test skip
        FL_CHECK_FALSE(skipIsFailure());
        return;
    }
    std::ifstream ports; // okay std namespace: host fixture diagnostics and files
    for (int i = 0; i < 1000; ++i) {
        ports.open((root + "/ports").c_str());
        if (ports.good()) break;
        ports.clear();
        fl::this_thread::sleep_for(fl::chrono::milliseconds(10)); // ok sleep for: direct state machine pump uses wall time
    }
    FL_REQUIRE_TRUE(ports.good());
    fl::string line;
    char readyLine[512]{};
    ports.getline(readyLine, sizeof(readyLine));
    line = readyLine;
    if (line.find("SKIP:") == 0) {
        std::cout << line.c_str() << std::endl; // okay std namespace: host fixture diagnostics and files
        FL_CHECK_FALSE(skipIsFailure());
        return;
    }
    FL_CHECK_EQ(fl::net::http::FetchOptions("").options().timeout_ms, 5000);
    const char* modes[] = {"ows_length", "ows_chunked", "success", "untrusted", "expired", "wrong", "old", "truncated", "chunked", "slow", "dropped", "http", "redirect", "ip", "no_length", "bad_final", "missing", "symbol", "implicit", "head", "empty", "large_chunked"};
    for (const char* mode : modes) {
        int port = 0;
        ports >> port;
        FL_REQUIRE_GT(port, 0);
        missingLibrary = fl::string(mode) == "missing";
        missingSymbol = fl::string(mode) == "symbol";
        const bool plain = fl::string(mode) == "http";
        const fl::string url = fl::string(plain ? "http://localhost:" : fl::string(mode) == "success" ? "HTTPS://localhost:" : fl::string(mode) == "ip" ? "https://127.0.0.1:" : fl::string(mode) == "implicit" ? "localhost:" : "https://localhost:") + fl::to_string(port) + "/";
        fl::net::http::FetchOptions options(url);
        if (fl::string(mode) == "head") options.method("HEAD");
        // Generous limits: a loaded CI host with sanitizers is many times slower.
        options.timeout(fl::string(mode) == "slow" ? 2000 : 15000);
        auto promise = fl::task::Promise<fl::net::http::Response>::create();
        const fl::string caPath = root + "/ca.pem";
        testCa = fl::string(mode) == "untrusted" ? nullptr : caPath.c_str();
        fl::net::http::TestFetchRequest request(url, options, promise);
        int ticks = 0;
        static size_t allocated;
        allocated = 0;
        bool measuring = false;
        bool sawHandshake = false;
        const auto start = fl::chrono::steady_clock::now();
        while (!request.is_done() && (fl::chrono::steady_clock::now() - start).count() < 20000000) {
            const auto before = fl::chrono::steady_clock::now();
            const auto state = request.get_state();
            if (state == fl::net::http::TestFetchRequest::TLS_HANDSHAKE) sawHandshake = true;
            if (fl::string(mode) == "large_chunked" && state == fl::net::http::TestFetchRequest::RECEIVING && !measuring) {
                measuring = true;
                fl::libc_impl::set_malloc_hook([](size_t n) { allocated += n; return true; });
            }
            request.update();
            const auto elapsed = fl::chrono::duration_cast<fl::chrono::milliseconds>(fl::chrono::steady_clock::now() - before).count();
            if (elapsed >= 100) std::cout << "Slow update state=" << state << " ms=" << elapsed << std::endl; // okay std namespace: host fixture diagnostics and files
            // The "slow" server stalls for the full 2 s timeout, so an update that
            // blocks on it takes about 2 s. Half of that still catches it, and a
            // busy host that pauses this process for a moment does not fail.
            FL_CHECK_LT((fl::chrono::steady_clock::now() - before).count(), 1000000);
            ++ticks; // The LED loop can continue between every update.
            fl::this_thread::sleep_for(fl::chrono::milliseconds(1)); // ok sleep for: direct state machine pump uses wall time
        }
        fl::libc_impl::set_malloc_hook(nullptr);
        const fl::string name(mode);
        if (name == "large_chunked") FL_CHECK_LT(allocated, 128u * 1024 * 1024);
        const bool success = name == "success" || name == "chunked" || plain || name == "redirect" || name == "ip" || name == "implicit" || name == "head" || name == "empty" || name == "large_chunked" || name == "ows_length" || name == "ows_chunked";
        std::cout << "TLS scenario: " << mode << std::endl; // okay std namespace: host fixture diagnostics and files
        FL_REQUIRE_TRUE(request.is_done()); // Report a hang here, not as a later symptom.
        FL_CHECK_EQ(promise.is_resolved(), success);
        if (promise.is_resolved()) {
            if (name == "large_chunked") FL_CHECK_EQ(promise.value().text(), fl::string(2u * 1024 * 1024, 'x'));
            else FL_CHECK_EQ(promise.value().text(), name == "redirect" || name == "head" || name == "empty" ? "" : "hello");
            FL_CHECK_EQ(promise.value().status(), name == "redirect" ? 302 : name == "empty" ? 204 : 200);
        }
        if (promise.is_rejected()) {
            const fl::string message = promise.error().message;
            std::cout << "TLS result: " << mode << ": " << message.c_str() << std::endl; // okay std namespace: host diagnostics
            if (name == "missing" || name == "symbol") FL_CHECK_NE(message.find("OpenSSL"), fl::string::npos);
            if (name == "expired") FL_CHECK_NE(message.find("expired"), fl::string::npos);
            if (name == "wrong") FL_CHECK_NE(message.find("host mismatch"), fl::string::npos);
            if (name == "untrusted") FL_CHECK_NE(message.find("untrusted"), fl::string::npos);
            if (name == "slow") FL_CHECK_NE(message.find("timeout"), fl::string::npos);
        }
        if (name == "success" || name == "ip") {
            std::ifstream sni((root + "/" + name + ".sni").c_str()); // okay std namespace: host fixture file
            FL_REQUIRE_TRUE(sni.good());
            char actual[128]{};
            sni.getline(actual, sizeof(actual));
            FL_CHECK_EQ(fl::string(actual), name == "ip" ? "" : "localhost");
        }
        if (name == "slow") {
            std::ifstream hello((root + "/slow.hello").c_str()); // okay std namespace: fixture handshake evidence
            FL_CHECK_TRUE(hello.good());
            FL_CHECK_TRUE(sawHandshake);
            FL_CHECK_GT(ticks, 20);
            FL_CHECK_LT((fl::chrono::steady_clock::now() - start).count(), 2800000);
        }
    }
    missingSymbol = false;
    missingLibrary = true;
    fl::platforms::TestOpenSslLoader unavailable;
    FL_CHECK_FALSE(unavailable.ready());
    missingLibrary = false;
    auto invalid = fl::task::Promise<fl::net::http::Response>::create();
    fl::net::http::TestFetchRequest unsupported("ftp://localhost/", fl::net::http::FetchOptions(""), invalid);
    FL_REQUIRE_TRUE(invalid.is_rejected());
    FL_CHECK_NE(invalid.error().message.find("scheme"), fl::string::npos);
    std::ifstream cleartext((root + "/cleartext").c_str()); // okay std namespace: host fixture diagnostics and files
    FL_CHECK_FALSE(cleartext.good());
}
FL_TEST_CASE("native transport allocation refusal fails cleanly") {
    fl::libc_impl::set_malloc_hook([](size_t) { return false; });
    fl::platforms::TestTlsStream stream;
    fl::platforms::HostResolver resolver;
    resolver.start("localhost");
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_CHECK_TRUE(stream.ready());
    FL_CHECK_FALSE(stream.started());
    FL_CHECK_EQ(stream.handshake(), -1);
    FL_CHECK_TRUE(resolver.started());
    FL_CHECK_TRUE(resolver.ready());
    FL_CHECK_FALSE(resolver.ok());
}

} // namespace
}

#endif // POSIX host test
