//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/compression.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/brotli.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>

#include <sgcl/net/http/compression.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/zlib.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>
#include <src/net/http/compression_state.h>
#include <string>
#include <string_view>

#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        std::string_view choose_coding(std::string_view accept, const vector<string>& ours) noexcept {
            // the q of a coding in the field: -1 when it is not named
            auto q_of = [&](std::string_view coding) -> int {
                int found = -1;
                std::string_view list = accept;
                while (!list.empty()) {
                    const size_t comma = list.find(',');
                    std::string_view item = trim_ows(list.substr(0, comma));
                    list = comma == std::string_view::npos ? std::string_view() : list.substr(comma + 1);
                    const size_t semi = item.find(';');
                    const std::string_view name = trim_ows(item.substr(0, semi));
                    if (!iequal(name, coding)) {
                        continue;
                    }
                    int q = 1000;
                    std::string_view params = semi == std::string_view::npos ? std::string_view() : item.substr(semi + 1);
                    while (!params.empty()) {
                        const size_t s2 = params.find(';');
                        std::string_view p = trim_ows(params.substr(0, s2));
                        params = s2 == std::string_view::npos ? std::string_view() : params.substr(s2 + 1);
                        if (p.size() >= 2 && (p[0] == 'q' || p[0] == 'Q') && p[1] == '=') {
                            // qvalue = ( "0" [ "." 0*3DIGIT ] ) / ( "1" [ "." 0*3("0") ] )
                            std::string_view v = p.substr(2);
                            int value = 0;
                            if (!v.empty() && (v[0] == '0' || v[0] == '1')) {
                                value = (v[0] - '0') * 1000;
                                if (v.size() > 2 && v[1] == '.') {
                                    int scale = 100;
                                    for (size_t i = 2; i < v.size() && i < 5 && v[i] >= '0' && v[i] <= '9'; ++i) {
                                        value += (v[i] - '0') * scale;
                                        scale /= 10;
                                    }
                                }
                            }
                            q = value > 1000 ? 1000 : value;
                        }
                    }
                    found = q;
                }
                return found;
            };
            const int star = q_of("*");
            for (auto& c : ours) {
                const int q = q_of(c.as_string_view());
                if (q > 0 || (q < 0 && star > 0)) {
                    return c.as_string_view();
                }
            }
            return {};
        }

        bool compressible_type(std::string_view content_type, const vector<string>& types) noexcept {
            const std::string_view type = trim_ows(content_type.substr(0, content_type.find(';')));
            for (auto& t : types) {
                const std::string_view x = t.as_string_view();
                if (!x.empty() && x.back() == '/') {
                    if (type.size() > x.size() && iequal(type.substr(0, x.size()), x)) {
                        return true;
                    }
                } else if (iequal(type, x)) {
                    return true;
                }
            }
            return false;
        }

        void compress_at_head(const CompressionState& st, std::string_view coding, WriterImpl& w) {
            const bool bodyful = !w.head_request && !WriterImpl::bodiless(w.status) && w.status != status::partial_content;
            const string ctype = w.fields.get("Content-Type");
            if (!bodyful || !compressible_type(ctype.as_string_view(), st.types) || HeadersAccess::count(w.fields, "content-encoding")) {
                return;
            }
            add_vary(w.fields, "Accept-Encoding");   // not twice when the handler or another middleware named it
            if (coding.empty()) {
                return;
            }
            // a whole body below the least worth it goes as it is; a flushed
            // one is compressed whatever its first piece
            const uint64_t buffered = uint64_t(w.body.size()) + (w.has_file ? w.file_n : 0);
            if (w.finishing && buffered < st.min_size) {
                return;
            }
            if (coding == "gzip") {
                w.filter = make_tracked<EncodingFilter<compress::gzip::writer, compress::gzip::options>>(compress::gzip::options{st.gzip_level});
            } else if (coding == "deflate") {
                w.filter = make_tracked<EncodingFilter<compress::zlib::writer, compress::zlib::options>>(compress::zlib::options{st.gzip_level});
            } else if (coding == "br") {
                w.filter = make_tracked<EncodingFilter<compress::brotli::writer, compress::brotli::options>>(compress::brotli::options{st.brotli_level});
            } else if (coding == "zstd") {
                // RFC 9659 §3: a window of 8 MB at most, which the levels past 19 would pass
                compress::zstd::options zo{st.zstd_level};
                zo.checksum = false;   // TCP and TLS check the bytes already; a content checksum costs every response
                zo.window_log = st.zstd_level.value() > 19 ? 23 : 0;
                w.filter = make_tracked<EncodingFilter<compress::zstd::writer, compress::zstd::options>>(zo);
            } else {
                return;
            }
            w.fields.set("Content-Encoding", string(coding));
            w.fields.erase("Content-Length");
            w.fields.erase("Accept-Ranges");
            // the bytes differ from the identity's: a strong tag made weak
            // (RFC 9110 §8.8.3: a strong tag is of one representation's bytes)
            if (auto tag = HeadersAccess::find(w.fields, "etag"); tag && !(tag->size() > 1 && (*tag)[0] == 'W' && (*tag)[1] == '/')) {
                w.fields.set("ETag", string::concat("W/", *tag));
            }
        }
    }

    compression::compression(const options& o)
    : _s(make_tracked<detail::CompressionState>()) {
        for (auto& e : o.encodings) {
            if (detail::iequal(e.as_string_view(), "gzip") || detail::iequal(e.as_string_view(), "deflate") || detail::iequal(e.as_string_view(), "br") ||
                detail::iequal(e.as_string_view(), "zstd")) {
                _s->encodings.push_back(e);
            }
        }
        _s->gzip_level = o.gzip_level;
        _s->brotli_level = o.brotli_level;
        _s->zstd_level = o.zstd_level;
        _s->min_size = o.min_size;
        _s->types = o.types;
    }

    auto compression::_wrap(detail::Step next) const -> detail::Step {
        return [st = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            auto& req = *detail::RequestAccess::impl(r);
            const std::string_view coding = detail::choose_coding(detail::HeadersAccess::find(req.fields, "accept-encoding").value_or(std::string_view()),
                                                                  st->encodings);
            detail::add_before_head(*detail::WriterAccess::impl(w), [st, coding = string(coding)](detail::WriterImpl& wi) {
                detail::compress_at_head(*st, coding.as_string_view(), wi);
            });
            return next(r, w);
        };
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        auto EncodedBytes::write(span<const byte> in) -> expected<size_t, io::error> {
            if (target) {
                target->append(in.data(), in.size());   // straight into the response's body
            } else {
                bytes.append(reinterpret_cast<const char*>(in.data()), in.size());
            }
            return in.size();
        }
    }
}
