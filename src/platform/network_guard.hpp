// Desktop test guard: limits the process, including FFmpeg inside libmpv, to
// one server. Switch uses the libraries' native networking without wrappers.
#pragma once
#include "../core/url.hpp"

namespace pp {

// Until this is called, desktop tests allow no connection. Call before threads.
void allowOnlyServer(const Url &server);

} // namespace pp
