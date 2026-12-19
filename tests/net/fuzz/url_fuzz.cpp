//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::url on any bytes, without an oracle: the properties the WHATWG
// parser and serializer promise. The first byte picks the path, the rest is
// split at NUL bytes into the input and, where the path takes them, a base
// or a setter's value. What must hold:
//   - a URL parsed has an href of ASCII alone, without a tab or a line
//     break, and that href parsed again is the same URL, part by part
//     (parse(to_string(u)) == u);
//   - the same with a base, and resolve(reference) is parse(reference, base);
//   - a setter's result is a URL whose href parses to itself, and the
//     setter applied a second time with the same value changes nothing;
//   - query_params' serialization, parsed and written again, is the same,
//     and the length it tracks is that of its serialization after parse,
//     add, set and erase.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/url_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/url.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    void same(const net::url& a, const net::url& b) {
        check(a == b);
        check(a.to_string() == b.to_string());
        check(a.scheme() == b.scheme());
        check(a.username() == b.username());
        check(a.password() == b.password());
        check(a.host() == b.host());
        check(a.hostname() == b.hostname());
        check(a.port() == b.port());
        check(a.path() == b.path());
        check(a.query() == b.query());
        check(a.fragment() == b.fragment());
        check(a.has_query() == b.has_query());
        check(a.has_fragment() == b.has_fragment());
        check(a.has_opaque_path() == b.has_opaque_path());
        check(a.has_host() == b.has_host());
        check(a.origin() == b.origin());
    }

    // the length query_params tracks is that of what it writes
    void tracked(const net::query_params& q) {
        check(net::detail::UrlAccess::written_size(q) == q.to_string().size());
    }

    // The memory mode measures the library's first reading of the input
    // (tests/fuzz/memory.h): the checks below read the same text again
    // (its href parsed back, its query's text parsed back, a setter's second
    // call, a later URL's stability), work a reading has already measured,
    // whose memory, counted whole, would set the row at so many readings
    // instead of one (fuzz-mem review: the row was 256 for four)
    int readings = 0;   // stable()'s calls, this input

    // href: ASCII, no tab or line break; parsed again, the same URL
    void stable(const net::url& u) {
        std::optional<sgcl_fuzz::unmetered> again;
        if (readings++ > 0) {
            again.emplace();   // a second URL's checks: the same work again
        }
        string href = u.to_string();
        for (unsigned char c : href.as_string_view()) {
            check(c < 0x80 && c != '\t' && c != '\n' && c != '\r');
        }
        // the query's pairs: the first reading of the query, measured
        auto params = u.query_params();
        tracked(params);
        string q = params.to_string();
        std::optional<sgcl_fuzz::unmetered> repeat;
        if (!again) {
            repeat.emplace();   // read back: the same text again
        }
        auto back = net::url::parse(href);
        check(back.has_value());
        same(u, *back);
        auto again_params = net::query_params::parse(q);
        check(again_params.has_value());
        check(again_params->to_string() == q);
    }

    template<class F>
    void setter(const net::url& u, F set) {
        auto once = set(u);
        if (!once) {
            return;
        }
        stable(*once);
        sgcl_fuzz::unmetered again;   // the setter's second call: the same work again
        auto twice = set(*once);
        check(twice.has_value());
        same(*once, *twice);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    readings = 0;
    uint8_t mode = data[0];
    std::string_view rest(reinterpret_cast<const char*>(data + 1), size - 1);
    std::vector<std::string_view> parts;
    size_t at = 0;
    while (parts.size() < 2) {
        size_t nul = rest.find('\0', at);
        if (nul == std::string_view::npos) {
            break;
        }
        parts.push_back(rest.substr(at, nul - at));
        at = nul + 1;
    }
    parts.push_back(rest.substr(at));
    string input(parts[0]);
    string other(parts.size() > 1 ? parts[1] : std::string_view());

    auto u = net::url::parse(input);
    if (u) {
        stable(*u);
    }
    switch (mode % 4) {
        case 0: {
            // the input a reference against a base (the second part)
            auto base = net::url::parse(other);
            if (!base) {
                break;
            }
            auto r = net::url::parse(input, *base);
            auto r2 = base->resolve(input);
            check(r.has_value() == r2.has_value());
            if (r) {
                same(*r, *r2);
                stable(*r);
            }
            break;
        }
        case 1:
        case 2: {
            // a setter on the input's URL with the second part as the value
            if (!u) {
                break;
            }
            switch ((mode >> 2) % 10) {
                case 0: setter(*u, [&](const net::url& x) { return x.with_scheme(other); }); break;
                case 1: setter(*u, [&](const net::url& x) { return x.with_username(other); }); break;
                case 2: setter(*u, [&](const net::url& x) { return x.with_password(other); }); break;
                case 3: setter(*u, [&](const net::url& x) { return x.with_host(other); }); break;
                case 4: setter(*u, [&](const net::url& x) { return x.with_hostname(other); }); break;
                case 5: {
                    optional<uint16_t> port;
                    if (other.size() >= 2) {
                        port = uint16_t(uint8_t(other[0]) | uint8_t(other[1]) << 8);
                    }
                    setter(*u, [&](const net::url& x) { return x.with_port(port); });
                    break;
                }
                case 6: setter(*u, [&](const net::url& x) { return x.with_path(other); }); break;
                case 7: setter(*u, [&](const net::url& x) { return x.with_query(other); }); break;
                case 8: setter(*u, [&](const net::url& x) { return x.with_fragment(other); }); break;
                case 9: {
                    auto parsed = net::query_params::parse(other);
                    check(parsed.has_value());
                    auto params = *parsed;
                    setter(*u, [&](const net::url& x) { return x.with_query(params); });
                    setter(*u, [&](const net::url& x) { return expected<net::url, io::error>(x.without_fragment()); });
                    break;
                }
            }
            break;
        }
        case 3: {
            // the input as a query alone
            auto read = net::query_params::parse(input);
            check(read.has_value());
            auto parsed = *read;
            tracked(parsed);
            string q = parsed.to_string();
            {
                sgcl_fuzz::unmetered repeat;   // read back: the same text again
                auto again = net::query_params::parse(q);
                check(again.has_value());
                check(again->to_string() == q);
            }
            // first(text, name) is parse(text).get(name): for the text's first
            // and last 16 names (a call reads the whole text: every name of
            // a large one would be quadratic in the input), and for one it
            // does not hold
            size_t k = 0;
            for (auto& p : parsed) {
                if (k < 16 || k + 16 >= parsed.size()) {
                    check(*net::query_params::first(input, p.first) == parsed.get(p.first));
                }
                ++k;
            }
            check(*net::query_params::first(input, string("\x01no such name")) == parsed.get(string("\x01no such name")));
            // the length tracked through the changes: the second part added
            // under its own name and set under the first pair's, then the
            // pairs of that name erased
            check(parsed.add(other, input).has_value());
            tracked(parsed);
            const string name = parsed.empty() ? other : parsed.begin()->first;
            check(parsed.set(name, other).has_value());
            tracked(parsed);
            check(parsed.get(name) == other);
            parsed.erase(name);
            tracked(parsed);
            check(!parsed.contains(name));
            break;
        }
    }
    return 0;
}
