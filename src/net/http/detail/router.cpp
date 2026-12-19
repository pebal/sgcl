//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/router.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/net/url.h>
#include <src/net/http/detail/router.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::http::detail {
    PathSegments::PathSegments(std::string_view path) noexcept {
        size_t n = 1;
        if (!path.empty() && path.front() == '/') {
            n = size_t(std::count(path.begin() + 1, path.end(), '/')) + 1;
        }
        _views.resize(n + 1);   // one more for with_empty_end; no growth after it, so the views keep their place
        if (path.empty() || path.front() != '/') {
            _views[_n++] = _segment(path, path.size());
            return;
        }
        path.remove_prefix(1);
        for (;;) {
            auto slash = path.find('/');
            _views[_n++] = _segment(path.substr(0, slash), path.size());
            if (slash == std::string_view::npos) {
                break;
            }
            path.remove_prefix(slash + 1);
        }
    }

    auto PathSegments::_segment(std::string_view s, size_t rest) noexcept -> std::string_view {
        if (s.find('%') == std::string_view::npos) {
            return s;
        }
        char* out;
        if (_used + s.size() <= Buffer) {
            out = _buffer + _used;
        } else {
            if (_spill.empty()) {
                _spill.resize(rest + 1);   // what is left of the path: nothing unescaped is longer
            }
            out = _spill.data() + _spilled;
        }
        size_t k = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '%' && i + 2 < s.size()) {
                int hi = net::detail::url_hex(uint8_t(s[i + 1]));
                int lo = net::detail::url_hex(uint8_t(s[i + 2]));
                if (hi >= 0 && lo >= 0) {
                    out[k++] = char(hi * 16 + lo);
                    i += 2;
                    continue;
                }
            }
            out[k++] = s[i];
        }
        if (out == _buffer + _used) {
            _used += k;
        } else {
            _spilled += k;
        }
        return std::string_view(out, k);
    }
}
