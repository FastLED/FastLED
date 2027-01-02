#pragma once
// IWYU pragma: private

#include "fl/net/http/fetch_rules.h"

namespace fl { namespace platforms { namespace detail {

bool esp_fetch_read_retry(int received, int error, int again,
                                 int would_block, int timed_out) FL_NO_EXCEPT;

// Size includes the request line, longest header, and margin; zero rejects
// requests exceeding the 16 KiB ESP transmit-buffer limit.
size_t esp_fetch_tx_size(const fl::net::http::RequestOptions& options,
                               const fl::net::http::detail::FetchUrl& url) FL_NO_EXCEPT;

} } } // namespace fl::platforms::detail
