//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/zip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/error.h>
#include <src/office/detail/package.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::office::detail {
    namespace {
        io::error past_limit() {
            return io::error(std::make_error_code(std::errc::file_too_large), "read", "office: a part past the limit");
        }
    }

    expected<size_t, io::error> BoundedReader::read(span<byte> b) {
        if (count >= _limit && b.size()) {
            // one byte more says whether the part goes on past the limit
            byte one[1];
            auto n = _in.read(span<byte>(one, 1));
            if (!n) {
                return n;
            }
            if (*n == 0) {
                return size_t(0);
            }
            exceeded = true;
            return unexpected<io::error>(past_limit());
        }
        size_t room = size_t(std::min<uint64_t>(b.size(), _limit - count));
        auto n = _in.read(b.first(room));
        if (n) {
            count += *n;
        }
        return n;
    }

    // The same over the part's async form: the slice handed on, cut to
    // what the limit leaves; at the limit the one byte read into the
    // caller's first (a byte there is the error, the part past the limit)
    async::task<expected<size_t, io::error>> BoundedReader::async_read(slice<byte> b) noexcept {
        if (count >= _limit && b.size()) {
            auto n = co_await _in.async_read(b.first(1));
            if (!n) {
                co_return n;
            }
            if (*n == 0) {
                co_return size_t(0);
            }
            exceeded = true;
            co_return unexpected<io::error>(past_limit());
        }
        size_t room = size_t(std::min<uint64_t>(b.size(), _limit - count));
        auto n = co_await _in.async_read(b.first(room));
        if (n) {
            count += *n;
        }
        co_return n;
    }

    namespace {
        bool iequal(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                char x = a[i], y = b[i];
                if (x >= 'A' && x <= 'Z') x = char(x + 32);
                if (y >= 'A' && y <= 'Z') y = char(y + 32);
                if (x != y) {
                    return false;
                }
            }
            return true;
        }

    }

    uint64_t part_bound(uint64_t stored, bool raw, const PartLimits& l) noexcept {
        if (raw) {
            return std::min(l.max_part_bytes, stored);
        }
        uint64_t ratio = std::max<uint64_t>(1, l.max_ratio);
        uint64_t by_ratio = stored > UINT64_MAX / ratio ? UINT64_MAX : stored * ratio;
        return std::min(l.max_part_bytes, std::max<uint64_t>(by_ratio, 1024));
    }

    optional<compress::zip::entry> find_part(const compress::zip::archive& z, std::string_view name) {
        while (!name.empty() && name.front() == '/') {
            name.remove_prefix(1);
        }
        if (auto e = z.find(string(name))) {
            return e;
        }
        for (const auto& e : z.entries()) {
            if (iequal(e.name.as_string_view(), name)) {
                return e;
            }
        }
        return nullopt;
    }

    expected<optional<PartStream>, error> open_part(const compress::zip::archive& z, const PartLimits& l, std::string_view name) {
        auto e = find_part(z, name);
        if (!e) {
            return optional<PartStream>();
        }
        auto r = z.reader(*e);
        if (!r) {
            return unexpected<error>(make_error(error::reason::corrupt, name, {}, r.error().message().as_string_view()));
        }
        PartStream s;
        s.guard = make_tracked<BoundedReader>(*r, part_bound(e->compressed_size, e->method == compress::zip::method::store, l));
        s.in = io::reader(s.guard);
        return optional<PartStream>(std::move(s));
    }

    expected<optional<std::string>, error> read_part(const compress::zip::archive& z, const PartLimits& l, std::string_view name) {
        auto s = open_part(z, l, name);
        if (!s) {
            return unexpected<error>(s.error());
        }
        if (!*s) {
            return optional<std::string>();
        }
        std::string out;
        byte buf[16384];
        for (;;) {
            auto n = (*s)->in.read(span<byte>(buf, sizeof(buf)));
            if (!n) {
                if ((*s)->guard->exceeded) {
                    return unexpected<error>(make_error(error::reason::limit_exceeded, name, {}, "a part past sheet_read_options' limits (max_part_bytes, max_ratio)"));
                }
                return unexpected<error>(make_error(error::reason::corrupt, name, {}, n.error().message().as_string_view()));
            }
            if (*n == 0) {
                break;
            }
            out.append(reinterpret_cast<const char*>(buf), *n);
        }
        return optional<std::string>(std::move(out));
    }

    error part_error(std::string_view part, const encoding::xml::reader& r, const BoundedReader* guard) {
        if (guard && guard->exceeded) {
            return make_error(error::reason::limit_exceeded, part, {}, "a part past sheet_read_options' limits (max_part_bytes, max_ratio)");
        }
        if (r.last_error()) {
            const auto& e = *r.last_error();
            if (e.code() == encoding::errc::io && e.io_error()) {
                return make_error(error::reason::corrupt, part, {}, e.io_error()->message().as_string_view());
            }
            return make_error(error::reason::corrupt, part, {}, e.message().as_string_view());
        }
        return make_error(error::reason::corrupt, part, {}, "the XML ends early");
    }

    error make_error(error::reason why, std::string_view part, std::string_view cell, std::string_view words) {
        return error(why, string(part), string(cell), string(words));
    }

    encoding::xml::options part_xml_options() noexcept {
        encoding::xml::options o;
        o.max_depth = 64;
        return o;
    }

    const encoding::xml::attr* attribute_local(const encoding::xml::token& t, std::string_view local) noexcept {
        for (const auto& a : t.attributes()) {
            if (local_of(a.name.as_string_view()) == local) {
                return &a;
            }
        }
        return nullptr;
    }

    const encoding::xml::attr* attribute_ns(const encoding::xml::token& t, std::string_view uri, std::string_view local) noexcept {
        for (const auto& a : t.attributes()) {
            if (a.namespace_uri.as_string_view() == uri && local_of(a.name.as_string_view()) == local) {
                return &a;
            }
        }
        return nullptr;
    }

    std::string_view local_of(std::string_view name) noexcept {
        size_t colon = name.find(':');
        return colon == std::string_view::npos ? name : name.substr(colon + 1);
    }

    expected<void, io::error> write_all(const io::writer& out, std::string_view data) {
        const byte* p = reinterpret_cast<const byte*>(data.data());
        size_t left = data.size();
        while (left) {
            auto n = out.write(span<const byte>(p, left));
            if (!n) {
                return unexpected<io::error>(n.error());
            }
            if (*n == 0) {
                return unexpected<io::error>(io::error(std::make_error_code(std::errc::io_error), "write", "office: a writer took nothing"));
            }
            p += *n;
            left -= *n;
        }
        return {};
    }
}
