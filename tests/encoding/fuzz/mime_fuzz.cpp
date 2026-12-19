//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::mime and data_url on any text. The readers run over libFuzzer's
// own buffer, of exactly the input's size, so that ASan sees a read past it;
// then the public functions over the same text. What must hold: a media type
// read writes a text that reads back to an equal type and writes the same
// text again; a refused one is refused at a place within the text; the
// essence of a type read is essence_of its text; sniffing names one of the
// types of the table; a data: URL read writes a URL that reads back to the
// same type and bytes. The parameters are also read by a model, the plain
// quadratic form of RFC 2231's joining (each piece checked against every one
// before it, each section looked for among all), on texts of at most 256
// parameters: the same failure at the same place, or the same parameters in
// the same order.
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/mime_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/encoding/encoding.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool same_bytes(const slice<const byte>& a, const slice<const byte>& b) {
        return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
    }

    using Params = std::vector<std::pair<std::string, std::string>>;

    // The model of the parameters' joining: the pieces as the reader cuts
    // them, a piece checked against every one kept before it (the same
    // value taken once, another value or a section both plain and extended
    // a failure at that piece, before any failure later in the text), then
    // each name in the order of its first piece: the extended single form,
    // else the sections from 0, else the plain value
    // (reached: the type and the subtype read, the parameters' part is the
    // model's)
    bool model_read(std::string_view s, Params& params, encoding::detail::MimeParse& e, bool& reached) {
        using namespace encoding::detail;
        size_t i = 0;
        const size_t n = s.size();
        while (i < n && mime_space(s[i])) {
            ++i;
        }
        size_t from = i;
        while (i < n && mime_token_char(s[i])) {
            ++i;
        }
        if (i == from || i >= n || s[i] != '/') {
            return false;
        }
        from = ++i;
        while (i < n && mime_token_char(s[i])) {
            ++i;
        }
        if (i == from) {
            return false;
        }
        while (i < n && mime_space(s[i])) {
            ++i;
        }
        reached = true;
        std::vector<MimePiece> cut;
        const bool read = mime_read_pieces(s, i, cut, e);
        std::vector<const MimePiece*> pieces;
        for (const MimePiece& p : cut) {
            bool again = false;
            for (const MimePiece* q : pieces) {
                if (q->name != p.name || q->section != p.section) {
                    continue;
                }
                if (q->extended == p.extended && q->value == p.value) {
                    again = true;
                } else if (q->extended == p.extended || p.section >= 0) {
                    e.why = "the parameter '" + p.name + "' named twice";
                    return e.fail(encoding::errc::duplicate_key, p.at);
                }
            }
            if (!again) {
                pieces.push_back(&p);
            }
        }
        if (!read) {
            return false;
        }
        auto piece_of = [&](const std::string& name, int section, bool extended) -> const MimePiece* {
            for (const MimePiece* q : pieces) {
                if (q->name == name && q->section == section && q->extended == extended) {
                    return q;
                }
            }
            return nullptr;
        };
        for (const MimePiece* first : pieces) {
            const std::string& name = first->name;
            bool seen = false;
            for (auto& q : params) {
                seen |= q.first == name;
            }
            if (seen) {
                continue;
            }
            const MimePiece* plain = piece_of(name, -1, false);
            const MimePiece* single = piece_of(name, -1, true);
            if (single) {
                if (auto v = mime_extended(single->value)) {
                    params.emplace_back(name, std::move(*v));
                    continue;
                }
            }
            if (piece_of(name, 0, false) || piece_of(name, 0, true)) {
                std::string joined;
                bool ok = true;
                for (int section = 0; ok; ++section) {
                    const MimePiece* piece = piece_of(name, section, false);
                    piece = piece ? piece : piece_of(name, section, true);
                    if (!piece) {
                        break;
                    }
                    if (!piece->extended) {
                        joined += piece->value;
                    } else if (section > 0) {
                        ok = mime_percent_decode(piece->value, joined);
                    } else {
                        std::string_view v = piece->value;
                        const size_t q1 = v.find('\'');
                        const size_t q2 = q1 == std::string_view::npos ? q1 : v.find('\'', q1 + 1);
                        ok = q2 != std::string_view::npos &&
                             (mime_iequal(v.substr(0, q1), "utf-8") || mime_iequal(v.substr(0, q1), "us-ascii")) &&
                             mime_percent_decode(v.substr(q2 + 1), joined);
                    }
                }
                if (ok) {
                    params.emplace_back(name, std::move(joined));
                    continue;
                }
            }
            if (plain) {
                params.emplace_back(name, plain->value);
            }
        }
        return true;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    const std::string_view in(reinterpret_cast<const char*>(data), size);
    // over the exact buffer
    std::string type, subtype;
    std::vector<std::pair<std::string, std::string>> params;
    encoding::detail::MimeParse e;
    const bool read = encoding::detail::mime_read(in, type, subtype, params, e);
    check(read || e.at <= size);
    if (std::count(in.begin(), in.end(), ';') <= 256) {
        Params model;
        encoding::detail::MimeParse f;
        bool reached = false;
        const bool modelled = model_read(in, model, f, reached);
        check(modelled == read);
        check(!reached || (read ? model == params : f.code == e.code && f.at == e.at && f.why == e.why));
    }
    const std::string_view sniffed = encoding::detail::sniff_type(in);
    check(sniffed.find('/') != std::string_view::npos);
    std::string url_type;
    vector<byte> url_bytes;
    error url_failed;
    const bool url = encoding::detail::data_url_read(in, url_type, url_bytes, url_failed);
    check(url || url_failed.offset() <= size);

    // the public functions over the same text, where it lies
    const std::string_view text = in;
    auto m = mime::parse(text);
    check(bool(m) == read);
    if (m) {
        check(m->essence() == mime::essence_of(text));
        const string written = m->to_string();
        auto back = mime::parse(written);
        check(back && *back == *m);
        check(back->to_string() == written);
        check(back->essence() == mime::essence_of(written));
    } else {
        check(m.error().offset() <= size);
    }
    check(mime::sniff(text) == string(sniffed));
    auto d = data_url::parse(text);
    check(bool(d) == url);
    if (d) {
        auto back = data_url::parse(d->to_string());
        check(back && back->type() == d->type() && same_bytes(back->bytes(), d->bytes()));
    }
    (void)mime::type_by_extension(text);
    (void)mime::extensions_by_type(text);
    return 0;
}
