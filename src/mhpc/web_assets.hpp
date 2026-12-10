#pragma once

// The WebGUI assets (vendored HTMX 2.0.4 and the stylesheet) are embedded at
// compile time from src/mhpc/assets/ with the C23/C++26 `#embed` directive, so
// they are served from /assets/* without touching the filesystem at runtime.
//
// GCC accepts `#embed` before C++26 as an extension; the diagnostic is silenced
// here so a C++20 build stays -Wpedantic clean.

#include <string_view>

namespace mhpc::web_assets {

namespace detail {

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wc++26-extensions"

inline constexpr char k_htmx_js_data[] = {
#embed "assets/htmx.min.js"
    , 0};

inline constexpr char k_style_css_data[] = {
#embed "assets/style.css"
    , 0};

#pragma GCC diagnostic pop

} // namespace detail

inline constexpr std::string_view k_htmx_js{detail::k_htmx_js_data, sizeof(detail::k_htmx_js_data) - 1U};
inline constexpr std::string_view k_style_css{detail::k_style_css_data, sizeof(detail::k_style_css_data) - 1U};

} // namespace mhpc::web_assets
