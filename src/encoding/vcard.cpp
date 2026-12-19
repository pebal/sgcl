//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/vcard.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/content_line.h>
#include <sgcl/encoding/detail/content_reader.h>
#include <sgcl/encoding/detail/files.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/vcard.h>
#include <sgcl/io/reader.h>

#include <cstddef>
#include <string>
#include <utility>

namespace sgcl::inline v1::encoding {
    namespace detail {
        auto VcardAccess::make(vector<content_line> properties) noexcept -> vcard {
            auto n = make_tracked<VcardNode>();
            n->properties = sgcl::detail::VectorRelease::release(properties);
            vcard c;
            c._node = std::move(n);
            return c;
        }
    }

    optional<vcard::property> vcard::property_of(string_view name) const noexcept {
        std::string u = detail::cl_upper(name);
        for (const property& p : _n().properties) {
            if (p.name().as_string_view() == u) {
                return p;
            }
        }
        return nullopt;
    }

    vector<vcard::property> vcard::properties_of(string_view name) const noexcept {
        std::string u = detail::cl_upper(name);
        vector<property> out;
        for (const property& p : _n().properties) {
            if (p.name().as_string_view() == u) {
                out.push_back(p);
            }
        }
        return out;
    }

    vcard vcard::set(const property& p) const noexcept {
        vector<property> props;
        bool placed = false;
        for (const property& q : _n().properties) {
            if (q.name() == p.name()) {
                if (!placed) {
                    props.push_back(p);
                    placed = true;
                }
            } else {
                props.push_back(q);
            }
        }
        if (!placed) {
            props.push_back(p);
        }
        return detail::VcardAccess::make(props);
    }

    vcard vcard::erase(string_view name) const noexcept {
        std::string u = detail::cl_upper(name);
        vector<property> props;
        for (const property& q : _n().properties) {
            if (q.name().as_string_view() != u) {
                props.push_back(q);
            }
        }
        return detail::VcardAccess::make(props);
    }

    bool operator==(const vcard& a, const vcard& b) noexcept {
        const auto& x = a._n().properties;
        const auto& y = b._n().properties;
        if (x.size() != y.size()) {
            return false;
        }
        for (size_t i = 0; i < x.size(); ++i) {
            if (!(x[i] == y[i])) {
                return false;
            }
        }
        return true;
    }

    expected<vcard, vcard::error> vcard::parse(string_view text) noexcept {
        return parse(text, options());
    }

    expected<vcard, vcard::error> vcard::parse(string_view text, const options& o) noexcept {
        auto all = parse_all(text, o);
        if (!all) {
            return unexpected<error>(std::move(all.error()));
        }
        if (all->size() != 1) {
            error e(errc::syntax, 0, string(all->empty() ? "no VCARD" : "more than one VCARD"));
            return unexpected<error>(std::move(e.locate(text)));
        }
        return (*all)[0];
    }

    expected<vector<vcard>, vcard::error> vcard::parse_all(string_view text, const options& o) noexcept {
        detail::ContentLimits limits;
        limits.max_depth = 1;   // a card holds no components
        limits.max_size = o.max_size;
        auto tree = detail::content_read(text, true, limits);
        if (!tree) {
            return unexpected<error>(std::move(tree.error()));
        }
        vector<vcard> out;
        for (size_t r : tree->roots) {
            if (tree->nodes[r].name.as_string_view() != "VCARD") {
                error e(errc::syntax, 0, string("a component that is no VCARD: " + std::string(tree->nodes[r].name.as_string_view())));
                return unexpected<error>(std::move(e.locate(text)));
            }
            out.push_back(detail::VcardAccess::make(std::move(tree->nodes[r].lines)));   // moved: the tree is dropped
        }
        return out;
    }

    expected<vcard, vcard::error> vcard::parse(const io::reader& in) {
        return parse(in, options());
    }

    expected<vcard, vcard::error> vcard::parse(const io::reader& in, const options& o) {
        auto all = detail::read_bounded(in, o.max_size);   // max_size + 1 bytes at most read and held
        if (!all) {
            return unexpected<error>(std::move(all.error()));
        }
        return parse(*all, o);
    }

    async::task<expected<vcard, vcard::error>> vcard::async_parse(io::reader in, options o) noexcept {
        auto all = co_await detail::async_read_bounded(in, o.max_size);
        if (!all) {
            co_return unexpected<error>(std::move(all.error()));
        }
        co_return parse(*all, o);
    }

    string vcard::to_string() const {
        std::string out = "BEGIN:VCARD\r\n";
        for (const property& p : _n().properties) {
            if (p.name().as_string_view() == "VERSION") {
                out.append(p.to_string().as_string_view());
            }
        }
        for (const property& p : _n().properties) {
            if (p.name().as_string_view() != "VERSION") {
                out.append(p.to_string().as_string_view());
            }
        }
        out += "END:VCARD\r\n";
        return string(out);
    }

    expected<vector<vcard>, vcard::error> vcard::load_all(string_view path) {
        // the file's handle keeps its path: the copy sits beside the open
        return detail::with_file(string(path), [](const io::reader& in) -> expected<vector<vcard>, error> {
            auto all = detail::read_bounded(in, options().max_size);
            if (!all) {
                return unexpected<error>(std::move(all.error()));
            }
            return vcard::parse_all(*all);
        });
    }
}

namespace sgcl::inline v1::encoding {
    vcard::vcard() noexcept
    : _node([] {
          auto n = make_tracked<detail::VcardNode>();
          vector<content_line> lines;
          lines.push_back(content_line("VERSION", "4.0"));
          n->properties = sgcl::detail::VectorRelease::release(lines);
          return n;
      }()) {
    }

    string vcard::text(string_view name, const string& fallback) const noexcept {
        auto p = property_of(name);
        return p ? p->text() : fallback;
    }

    string vcard::version() const noexcept {
        auto p = property_of("VERSION");
        return p ? p->value() : string();
    }

    vcard vcard::add(const property& p) const noexcept {
        vector<property> props(_n().properties.begin(), _n().properties.end());
        props.push_back(p);
        return detail::VcardAccess::make(props);
    }
}

namespace sgcl::inline v1::encoding {
    expected<vector<vcard>, vcard::error> vcard::parse_all(string_view text) noexcept {
        return parse_all(text, options());
    }

    async::task<expected<vcard, vcard::error>> vcard::async_parse(io::reader in) noexcept {
        return async_parse(std::move(in), options());
    }
}
