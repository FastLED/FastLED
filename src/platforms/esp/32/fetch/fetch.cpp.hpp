#include "platforms/esp/32/esp_fetch_backend.h"
#include "platforms/esp/32/fetch/esp_fetch_rules.hpp"
#ifdef FL_FETCH_HAS_ESP_BACKEND
#include "fl/net/http/fetch_worker.h"
#include "fl/net/http/certificate_dates.h"
#include "fl/task/task.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/cstring.h"
#include "fl/stl/mutex.h"
#include "fl/system/delay.h"
#include "platforms/esp/32/net/netif_ip.h"
// IWYU pragma: begin_keep
#include <esp_http_client.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <time.h>
#include <errno.h>
#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE) && CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#include <esp_crt_bundle.h>
#endif
// IWYU pragma: end_keep

namespace fl { namespace platforms {

class EspFetchBackendImpl {
    using Response = fl::net::http::Response;
    using Promise = fl::task::Promise<Response>;
    using FetchWorker = fl::net::http::detail::FetchWorker;
    struct Context {
        FetchWorker result;
        fl::net::http::detail::FetchUrl url;
        fl::net::http::RequestOptions options;
        fl::shared_ptr<Context> bootstrap;
        unsigned slot_index = 0;
        int (*bundle_verify)(void*, mbedtls_x509_crt*, int, fl::u32*) = nullptr;
        void* bundle_context = nullptr;
        Context(const fl::string& address, const fl::net::http::FetchOptions& opts) FL_NO_EXCEPT
            : result(fl::millis(), opts.options().timeout_ms), url(address), options(opts.options()) {
            result.head = options.method == "HEAD";
        }
    };
    struct Slot { fl::shared_ptr<Context> context; Promise promise; TaskHandle_t task = nullptr; };
    // Only the loop accesses slots; workers retain their own ownership. A timed
    // out worker still occupies a slot until it exits, so DNS cannot spawn an
    // unbounded number of orphan TLS stacks.
    static Slot* slots() FL_NO_EXCEPT { static Slot storage[2]; return storage; }
    static fl::net::http::detail::FetchAdmission& admission() FL_NO_EXCEPT {
        static fl::net::http::detail::FetchAdmission storage;
        return storage;
    }
    static fl::mutex& bundle_mutex() FL_NO_EXCEPT { static fl::mutex mutex; return mutex; }

    static int deny_verify(void*, mbedtls_x509_crt*, int, fl::u32* flags) FL_NO_EXCEPT {
        if (flags) *flags |= MBEDTLS_X509_BADCERT_OTHER;
        return MBEDTLS_ERR_X509_FATAL_ERROR;
    }

    static int verify_dates(void* arg, mbedtls_x509_crt* crt, int depth, fl::u32* flags) FL_NO_EXCEPT {
        using namespace fl::net::http::detail;
        auto* ctx = static_cast<Context*>(arg);
        if (!ctx || !ctx->bundle_verify || !crt || !flags) return deny_verify(nullptr, crt, depth, flags);
        // The bundle can clear trust flags. Invoke it before adding our dates.
        int ret = ctx->bundle_verify(ctx->bundle_context, crt, depth, flags);
        if (ret != 0) return ret;
        ::time_t epoch = ::time(nullptr);
        struct tm utc = {};
        if (epoch < 1700000000 || !::gmtime_r(&epoch, &utc)) return deny_verify(nullptr, crt, depth, flags);
        CertificateTime now{utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                            utc.tm_hour, utc.tm_min, utc.tm_sec};
        CertificateTime from{crt->valid_from.year, crt->valid_from.mon, crt->valid_from.day,
                            crt->valid_from.hour, crt->valid_from.min, crt->valid_from.sec};
        CertificateTime to{crt->valid_to.year, crt->valid_to.mon, crt->valid_to.day,
                          crt->valid_to.hour, crt->valid_to.min, crt->valid_to.sec};
        // Bundle roots contain names/public keys without dates. Check the
        // leaf and intermediates in the verified server chain, not those roots.
        if (!certificate_dates_valid(from, to, now)) {
            if (certificate_time_valid(from) && certificate_time_valid(now) &&
                certificate_time_compare(now, from) < 0) *flags |= MBEDTLS_X509_BADCERT_FUTURE;
            else *flags |= MBEDTLS_X509_BADCERT_EXPIRED;
            ctx->result.fail((*flags & MBEDTLS_X509_BADCERT_FUTURE)
                ? "Certificate not yet valid" : "Certificate expired");
            // Fatal returns abort traversal; a later leaf callback cannot
            // erase an intermediate date failure by clearing its own flags.
            return MBEDTLS_ERR_X509_FATAL_ERROR;
        }
        return 0;
    }

#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE) && CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
    template<unsigned Index> static esp_err_t attach_bundle(void* arg) FL_NO_EXCEPT {
        auto* conf = static_cast<mbedtls_ssl_config*>(arg);
        if (!conf) return ESP_FAIL;
#if MBEDTLS_VERSION_NUMBER < 0x03020000
        // Old SDKs have no HTTP-client version selector. Require TLS 1.2.
        mbedtls_ssl_conf_min_version(conf, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
#else
        mbedtls_ssl_conf_min_tls_version(conf, MBEDTLS_SSL_VERSION_TLS1_2);
#endif
        // IDF ignores attach's return, so leave fatal denial on any failure.
        mbedtls_ssl_conf_verify(conf, deny_verify, nullptr);
        esp_err_t ret;
        {
            // The SDK lazily initializes a process-wide bundle pointer.
            fl::lock_guard<fl::mutex> lock{bundle_mutex()};
            ret = esp_crt_bundle_attach(conf);
        }
        auto ctx = slots()[Index].context;
#if MBEDTLS_VERSION_MAJOR >= 3
        auto callback = conf->MBEDTLS_PRIVATE(f_vrfy);
        void* callback_context = conf->MBEDTLS_PRIVATE(p_vrfy);
#else
        auto callback = conf->f_vrfy;
        void* callback_context = conf->p_vrfy;
#endif
        if (ret != ESP_OK || !ctx || !callback || callback == deny_verify) {
            mbedtls_ssl_conf_verify(conf, deny_verify, nullptr);
            return ret == ESP_OK ? ESP_FAIL : ret;
        }
        ctx->bundle_verify = callback;
        ctx->bundle_context = callback_context;
        mbedtls_ssl_conf_verify(conf, verify_dates, ctx.get());
        return ESP_OK;
    }
#endif

    static esp_err_t event(esp_http_client_event_t* event) FL_NO_EXCEPT {
        auto& ctx = *static_cast<Context*>(event->user_data);
        return detail::esp_fetch_event<HTTP_EVENT_ON_HEADER, HTTP_EVENT_ON_DATA>(ctx.result, event, fl::millis());
    }

    // Owns the ESP-IDF handle on the worker stack, including early returns.
    struct Client {
        esp_http_client_handle_t handle;
        explicit Client(const esp_http_client_config_t& cfg) FL_NO_EXCEPT : handle(esp_http_client_init(&cfg)) {}
        ~Client() FL_NO_EXCEPT { if (handle) esp_http_client_cleanup(handle); }
    };

    // SDK releases/backports differ in whether the HTTP TLS getter exists.
    // Dependent lookup selects it when declared, otherwise the legacy fallback.
    template<typename Handle>
    static auto last_tls_error(Handle handle, int* error, int* flags, int) FL_NO_EXCEPT
        -> decltype(esp_http_client_get_and_clear_last_tls_error(handle, error, flags)) {
        return esp_http_client_get_and_clear_last_tls_error(handle, error, flags);
    }
    template<typename Handle>
    static esp_err_t last_tls_error(Handle, int*, int*, long) FL_NO_EXCEPT {
        return ESP_OK;
    }

    struct BodyTransport {
        esp_http_client_handle_t client;
        int last_errno = 0, last_read = 0;
        int tls_error = 0, tls_flags = 0;
        esp_err_t transport_error = ESP_OK;
        explicit BodyTransport(esp_http_client_handle_t handle) FL_NO_EXCEPT : client(handle) {}
        fl::u32 now() const FL_NO_EXCEPT { return fl::millis(); }
        bool complete() const FL_NO_EXCEPT { return esp_http_client_is_complete_data_received(client); }
        void timeout(fl::u32 ms) FL_NO_EXCEPT { esp_http_client_set_timeout_ms(client, static_cast<fl::i32>(ms)); }
        int read() FL_NO_EXCEPT {
            char byte;
            errno = 0;
            int received = esp_http_client_read(client, &byte, 1);
            last_errno = errno;
            last_read = received;
            // ESP-IDF 4.4 also returns 0 at once when the peer has closed.
            if (received == 0) vTaskDelay(1);
            return received;
        }
        bool retry() const FL_NO_EXCEPT {
            // New IDF returns its explicit EAGAIN code on a poll timeout;
            // 4.4 returns zero with errno unchanged. Neither is EOF proof.
            return detail::esp_fetch_read_retry(last_read, last_errno,
                ESP_ERR_HTTP_EAGAIN, EAGAIN, ETIMEDOUT);
        }
        void close() FL_NO_EXCEPT {
            // Closing destroys the TLS context, so collect its diagnostics first.
            if (last_read < 0 && !retry())
                transport_error = last_tls_error(client, &tls_error, &tls_flags, 0);
            esp_http_client_close(client);
        }
    };

    static void perform(Context& ctx) FL_NO_EXCEPT {
        using namespace fl::net::http::detail;
        bool bundle = false;
#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE) && CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
        bundle = true;
#endif
        bool network = netifHasUsableIp("WIFI_STA_DEF") || netifHasUsableIp("ETH_DEF");
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 1, 0)
        network = network || netifHasUsableIp(nullptr);
#endif
        const char* prerequisite = fetch_prerequisite(ctx.url.https, network,
            ::time(nullptr) >= 1700000000, bundle, true);
        if (prerequisite) { ctx.result.fail(prerequisite); ctx.result.finish(0, false, fl::millis()); return; }
        if (!ctx.url.valid() || !valid_request(ctx.options, ctx.url.address)) {
            ctx.result.fail(ctx.url.error ? ctx.url.error : "Invalid request fields");
            ctx.result.finish(0, false, fl::millis()); return;
        }
        esp_http_client_method_t method = HTTP_METHOD_GET;
        struct Method { const char* name; esp_http_client_method_t value; };
        const Method methods[] = {{"GET", HTTP_METHOD_GET}, {"POST", HTTP_METHOD_POST},
            {"PUT", HTTP_METHOD_PUT}, {"DELETE", HTTP_METHOD_DELETE}, {"HEAD", HTTP_METHOD_HEAD},
            {"OPTIONS", HTTP_METHOD_OPTIONS}, {"PATCH", HTTP_METHOD_PATCH}};
        bool found = ctx.options.method.empty();
        for (const auto& item : methods) {
            if (ctx.options.method == item.name) { method = item.value; found = true; break; }
        }
        if (!found) { ctx.result.fail("Unsupported ESP HTTP method"); ctx.result.finish(0, false, fl::millis()); return; }
        const size_t tx_size = detail::esp_fetch_tx_size(ctx.options, ctx.url);
        if (!tx_size) {
            ctx.result.fail("Request line plus longest header exceeds 16 KiB ESP TX limit");
            ctx.result.finish(0, false, fl::millis()); return;
        }
        esp_http_client_config_t cfg = {};
        cfg.buffer_size_tx = static_cast<fl::i32>(tx_size);
        cfg.url = ctx.url.address.c_str();
        cfg.method = method;
        cfg.disable_auto_redirect = true;
        cfg.skip_cert_common_name_check = false;
        const fl::u32 now = fl::millis();
        if (ctx.result.expired(now) || ctx.result.cancelled.load()) {
            ctx.result.fail("Request cancelled or timed out");
            ctx.result.finish(0, false, now); return;
        }
        cfg.timeout_ms = static_cast<fl::i32>(ctx.result.timeout - (now - ctx.result.start));
        cfg.event_handler = event;
        cfg.user_data = &ctx; // synchronous perform; ctx is owned throughout
#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE) && CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
        if (ctx.url.https) cfg.crt_bundle_attach = ctx.slot_index == 0 ? attach_bundle<0> : attach_bundle<1>;
#endif
        // tls_version first shipped in 5.2, with a 5.1.5 backport.
        // attach_bundle also enforces the minimum on older mbedTLS 2 and 3.
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0) || \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 1, 5) && ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 2, 0))
        cfg.tls_version = ESP_HTTP_CLIENT_TLS_VER_TLS_1_2;
#endif
        Client client{cfg};
        if (!client.handle) { ctx.result.fail(ctx.url.https ? "HTTPS needs more free memory" : "HTTP client allocation failed"); ctx.result.finish(0, false, fl::millis()); return; }
        bool configured = true;
        for (const auto& h : ctx.options.headers) {
            if (!reserved_header(h.first) && esp_http_client_set_header(client.handle, h.first.c_str(), h.second.c_str()) != ESP_OK)
                configured = false;
        }
        if (!ctx.options.body.empty() && esp_http_client_set_post_field(client.handle,
                ctx.options.body.c_str(), static_cast<fl::i32>(ctx.options.body.size())) != ESP_OK) configured = false;
        if (!configured) { ctx.result.fail("Request allocation failed"); ctx.result.finish(0, false, fl::millis()); return; }
        // Explicit I/O keeps transport lifetime on this task and lets the
        // worker observe cancellation between bounded reads. Event callbacks
        // collect data but never close a client underneath the SDK parser.
        esp_err_t status = esp_http_client_open(client.handle,
            static_cast<fl::i32>(ctx.options.body.size()));
        size_t written = 0;
        while (status == ESP_OK && !ctx.result.error && written < ctx.options.body.size()) {
            const fl::u32 tick = fl::millis();
            if (ctx.result.cancelled.load()) ctx.result.fail("Request cancelled");
            if (ctx.result.expired(tick)) ctx.result.fail("Request timeout");
            if (ctx.result.error) break;
            esp_http_client_set_timeout_ms(client.handle,
                static_cast<fl::i32>(ctx.result.timeout - (tick - ctx.result.start)));
            size_t count = ctx.options.body.size() - written;
            if (count > 512) count = 512;
            int sent = esp_http_client_write(client.handle, ctx.options.body.c_str() + written,
                static_cast<fl::i32>(count));
            if (sent <= 0) { status = ESP_ERR_HTTP_WRITE_DATA; break; }
            written += static_cast<size_t>(sent);
        }
        if (status == ESP_OK && !ctx.result.error) {
            const fl::u32 tick = fl::millis();
            if (ctx.result.cancelled.load()) ctx.result.fail("Request cancelled");
            if (ctx.result.expired(tick)) ctx.result.fail("Request timeout");
            if (!ctx.result.error) {
                esp_http_client_set_timeout_ms(client.handle,
                    static_cast<fl::i32>(ctx.result.timeout - (tick - ctx.result.start)));
                if (esp_http_client_fetch_headers(client.handle) < 0) status = ESP_ERR_HTTP_FETCH_HEADER;
            }
        }
        int code = esp_http_client_get_status_code(client.handle);
        bool no_body = ctx.result.head || code == 204 || code == 304;
        bool complete = false;
        int body_tls_error = 0, body_tls_flags = 0;
        int body_transport_error = 0;
        if (status == ESP_OK && !ctx.result.error) {
            ctx.result.check_body_length(code);
            if (no_body) complete = !ctx.result.error;
            else {
                BodyTransport transport{client.handle};
                complete = detail::esp_fetch_read_body(ctx.result, transport);
                body_tls_error = transport.tls_error;
                body_tls_flags = transport.tls_flags;
                body_transport_error = transport.transport_error;
                if (body_tls_error || body_tls_flags ||
                    (body_transport_error != ESP_OK && body_transport_error != ESP_FAIL)) status = ESP_FAIL;
            }
        }
        int tls_error = body_tls_error, tls_flags = body_tls_flags;
        int transport_error = body_transport_error ? body_transport_error : status;
        if (status != ESP_OK && !body_tls_error && !body_tls_flags && !body_transport_error) {
            esp_err_t last = last_tls_error(client.handle, &tls_error, &tls_flags, 0);
            if (last != ESP_OK && last != ESP_FAIL) transport_error = last;
        }
        ctx.result.finish_transport(code,
            status == ESP_OK && complete,
            status == ESP_OK ? nullptr : esp_fetch_error(transport_error, tls_error, tls_flags), fl::millis());
    }

    static void worker(void* arg) FL_NO_EXCEPT {
        auto* raw = static_cast<Context*>(arg);
        fl::shared_ptr<Context> self = fl::move(raw->bootstrap);
        perform(*self);
        // The slot still owns the context. Drop this reference here, because
        // FreeRTOS does not unwind C++ locals when the loop deletes the task.
        self.reset();
        raw->result.exited.store(true);
        // The loop deletes the task, which returns its stack at once. A task
        // that deletes itself keeps its stack until the idle task runs.
        for (;;) vTaskSuspend(nullptr);
    }

#if defined(CONFIG_FREERTOS_UNICORE) && CONFIG_FREERTOS_UNICORE
    // One core: a TLS handshake needs 1 to 2 seconds of CPU, and the loop may
    // never sleep. mbedTLS also blocks on an interrupt for every hardware
    // multiplication. At the loop's priority the worker then waits for the next
    // tick each time, gets about 4% of the core and never finishes; above it,
    // the loop starves. So workers run at the idle task's priority, which also
    // keeps the idle watchdog fed, and the loop sleeps in short slices, with
    // the workers raised above idle, while one of them has work to do.
    static constexpr fl::u32 kLoopMs = 10;
    static constexpr fl::u32 kSliceMs = 25;
    static void set_worker_priority(UBaseType_t priority) FL_NO_EXCEPT {
        for (int i = 0; i < 2; ++i) {
            if (slots()[i].task) vTaskPrioritySet(slots()[i].task, priority);
        }
    }
    static void share_core() FL_NO_EXCEPT {
        static fl::u32 last_slice = 0;
        if (fl::millis() - last_slice < kLoopMs) return;
        bool ready = false;
        for (int i = 0; i < 2; ++i) {
            if (slots()[i].task && eTaskGetState(slots()[i].task) == eReady) ready = true;
        }
        if (!ready) return; // Waiting for the network costs the loop nothing.
        set_worker_priority(tskIDLE_PRIORITY + 1);
        vTaskDelay(pdMS_TO_TICKS(kSliceMs));
        set_worker_priority(tskIDLE_PRIORITY);
        last_slice = fl::millis();
    }
    static constexpr UBaseType_t kWorkerPriority = tskIDLE_PRIORITY;
#else
    static void share_core() FL_NO_EXCEPT {}
    static constexpr UBaseType_t kWorkerPriority = tskIDLE_PRIORITY + 1;
#endif

public:
    static Promise start(const fl::string& address, const fl::net::http::FetchOptions& opts) FL_NO_EXCEPT {
        Promise promise = Promise::create();
        if (!promise.valid()) return promise;
        int index = admission().acquire();
        if (index < 0) { promise.complete_with_error(fl::task::Error("At most two ESP fetch requests may run")); return promise; }
        Slot* free = &slots()[index];
        auto ctx = fl::make_shared<Context>(address, opts);
        if (!ctx) {
            admission().release(index);
            promise.complete_with_error(fl::task::Error("Fetch allocation failed"));
            return promise;
        }
        free->context = ctx;
        free->promise = promise;
        ctx->slot_index = static_cast<unsigned>(index);
        auto handle = fl::make_shared<fl::task::Handle>();
        if (!handle) {
            free->context.reset();
            free->promise.clear();
            admission().release(index);
            promise.complete_with_error(fl::task::Error("Fetch poll allocation failed"));
            return promise;
        }
        *handle = fl::task::every_ms(1).then([ctx, promise, handle, free, index]() mutable {
            share_core();
            if (ctx->result.poll(promise, fl::millis())) {
                if (free->task) vTaskDelete(free->task);
                free->task = nullptr;
                free->context.reset();
                free->promise.clear();
                admission().release(index);
                handle->cancel();
            }
        });
        if (!handle->is_valid() || !handle->has_then()) {
            handle->cancel();
            *handle = fl::task::Handle();
            free->context.reset();
            free->promise.clear();
            admission().release(index);
            promise.complete_with_error(fl::task::Error("Fetch poll task allocation failed"));
            return promise;
        }
        if (fl::task::Scheduler::instance().add_task(*handle) <= 0) {
            handle->cancel();
            *handle = fl::task::Handle();
            free->context.reset();
            free->promise.clear();
            admission().release(index);
            promise.complete_with_error(fl::task::Error("Fetch scheduler allocation failed"));
            return promise;
        }
        ctx->bootstrap = ctx;
        // Full TLS handshakes used 3008 bytes on an ESP32-C6 and 3900 bytes on
        // an emulated ESP32. Leave headroom without reserving 16 KiB from the
        // same heap TLS needs for buffers.
        if (xTaskCreate(worker, "fl_fetch", 8192, ctx.get(), kWorkerPriority, &free->task) != pdPASS) {
            free->task = nullptr;
            ctx->bootstrap.reset();
            ctx->result.fail(ctx->url.https ? "HTTPS needs more free memory" : "Fetch worker allocation failed");
            ctx->result.finish(0, false, fl::millis());
            ctx->result.exited.store(true);
        }
        return promise;
    }

};

fl::task::Promise<fl::net::http::Response> EspFetchBackend::start(
    const fl::string& address, const fl::net::http::FetchOptions& opts) FL_NO_EXCEPT {
    return EspFetchBackendImpl::start(address, opts);
}

} } // namespace fl::platforms
#endif
