//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/dns_server/blocklist.h (DESIGN 570/571: the compiled library)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/dns_server/blocklist.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/blocklist.h>
#include <sgcl/async/blocking.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/io/file.h>
#include <src/net/dns_server/detail/rdata.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net {
    namespace {
        bool lower_name(std::string_view name, detail::DnsName& out) noexcept {
            if (!detail::dns_name_from_text(name, out)) {
                return false;
            }
            detail::dns_name_lower(out);
            return true;
        }

        void set_options(detail::BlocklistData& d, const dns::blocklist::options& o) noexcept {
            d.action = uint8_t(o.blocked);
            d.ttl = o.ttl;
        }
    }

    dns::blocklist::blocklist()
    : _d(make_tracked<detail::BlocklistData>()) {
    }

    dns::blocklist::blocklist(const vector<string>& entries, const options& o)
    : blocklist() {
        set_options(*_d, o);
        for (const auto& e : entries) {
            if (!detail::block_line(e.as_string_view(), *_d)) {
                ++_d->invalid;
            }
        }
    }

    dns::blocklist dns::blocklist::parse(string_view text, const options& o) {
        blocklist b;
        set_options(*b._d, o);
        detail::block_text(text, *b._d);
        return b;
    }

    namespace {
        // A file's lines added to the list
        expected<void, io::error> block_file(std::string_view path, detail::BlocklistData& d) {
            auto text = io::read_text(path);
            if (!text) {
                return unexpected(text.error());
            }
            detail::block_text(text->as_string_view(), d);
            return {};
        }
    }

    expected<dns::blocklist, io::error> dns::blocklist::load(string_view path, const options& o) {
        blocklist b;
        set_options(*b._d, o);
        if (auto r = block_file(path, *b._d); !r) {
            return unexpected(r.error());
        }
        return b;
    }

    expected<dns::blocklist, io::error> dns::blocklist::load(const vector<string>& paths, const options& o) {
        blocklist b;
        set_options(*b._d, o);
        for (const auto& p : paths) {
            if (auto r = block_file(p.as_string_view(), *b._d); !r) {
                return unexpected(r.error());
            }
        }
        return b;
    }

    async::task<expected<dns::blocklist, io::error>> dns::blocklist::async_load(string path, options o) noexcept {
        co_return co_await async::spawn_blocking([path, o] { return load(path, o); });
    }

    async::task<expected<dns::blocklist, io::error>> dns::blocklist::async_load(vector<string> paths, options o) noexcept {
        co_return co_await async::spawn_blocking([paths, o] { return load(paths, o); });
    }

    bool dns::blocklist::contains(string_view name) const noexcept {
        detail::DnsName lower;
        if (!lower_name(name, lower)) {
            return false;
        }
        return _d->lookup(lower) >= 0;
    }

    optional<string> dns::blocklist::match(string_view name) const {
        detail::DnsName lower;
        if (!lower_name(name, lower)) {
            return nullopt;
        }
        std::string_view line;
        if (_d->lookup(lower, &line) < 0) {
            return nullopt;
        }
        return string(line);
    }

    size_t dns::blocklist::size() const noexcept {
        return _d->blocks;
    }

    size_t dns::blocklist::exceptions() const noexcept {
        return _d->exceptions;
    }

    size_t dns::blocklist::invalid() const noexcept {
        return _d->invalid;
    }
}
