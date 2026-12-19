//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <src/encoding/detail/pem_block.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/detail/codec.h>
#include <sgcl/encoding/detail/position.h>
#include <sgcl/encoding/detail/radix.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/pem.h>
#include <src/core/detail/text_simd.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        // An error at an offset of the text, its line and column counted
        // now (the error's path alone)
        error pem_located(error e, std::string_view v) noexcept {
            auto p = position_of(v, e.offset());
            e.set_position(p.line, p.column);
            return e;
        }

        error pem_fail(std::string_view v, errc code, size_t at, const std::string& what) noexcept {
            return pem_located(error(code, at, string(what)), v);
        }

        // The boundary line at `at`, "-----" + word + label + "-----" and
        // white space: the label, or the error
        expected<std::string_view, error> pem_boundary(std::string_view v, size_t at, size_t prefix, const char* word) noexcept {
            auto line = pem_line(v, at);
            size_t from = at + prefix;
            size_t close = v.find("-----", from);
            if (close == std::string_view::npos || close + 5 > line.end) {
                return unexpected<error>(pem_fail(v, errc::syntax, line.end, std::string("a ") + word + " line without its closing dashes"));
            }
            auto label = v.substr(from, close - from);
            if (!pem_label(label)) {
                return unexpected<error>(pem_fail(v, errc::syntax, from, "a type that is not a label of RFC 7468"));
            }
            for (size_t i = close + 5; i < line.end; ++i) {
                if (v[i] != ' ' && v[i] != '\t') {
                    return unexpected<error>(pem_fail(v, errc::syntax, i, std::string("text after the dashes of the ") + word + " line"));
                }
            }
            return label;
        }

        // Whether the header lines from at end in an empty line: every
        // line before it has a colon or starts with white space
        bool pem_headers_end_empty(std::string_view v, size_t at) noexcept {
            while (at < v.size()) {
                auto line = pem_line(v, at);
                auto content = v.substr(line.begin, line.end - line.begin);
                if (pem_trim(content).empty()) {
                    return true;
                }
                bool indented = content[0] == ' ' || content[0] == '\t';
                if (content.starts_with("-----") || (!indented && content.find(':') == std::string_view::npos)) {
                    return false;
                }
                at = line.next;
            }
            return false;
        }

        // The first boundary line of the kind at or after from: its start,
        // or npos
        size_t pem_find_line(std::string_view v, size_t from, std::string_view start) noexcept {
            for (size_t at = from;;) {
                at = v.find(start, at);
                if (at == std::string_view::npos || at == 0 || v[at - 1] == '\n') {
                    return at;
                }
                ++at;
            }
        }
    }

    expected<PemBlock, error> pem_block(std::string_view v, size_t from, PemHeaders& headers, PemRoom room, void* context) {
        size_t at = pem_find_line(v, from, "-----BEGIN ");
        if (at == std::string_view::npos) {
            return PemBlock();
        }
        auto label = pem_boundary(v, at, 11, "BEGIN");
        if (!label) {
            return unexpected<error>(std::move(label.error()));
        }
        at = pem_line(v, at).next;

        // The headers of RFC 1421, when the first line has a colon: a
        // name and a value a line. RFC 1421 ends them with an empty
        // line, and only then may a line that starts with white space
        // go on with the value before it (the folding of RFC 822): a
        // block whose headers end in an empty line is read so. One
        // with no empty line after them is read as Go reads it — the
        // headers are the lines with a colon, and the first line
        // without one, indented or not, is the start of the base64 —
        // so that an indented line of base64 is never taken into a
        // header's value.
        if (at < v.size()) {
            auto first = pem_line(v, at);
            if (v.substr(first.begin, first.end - first.begin).find(':') != std::string_view::npos) {
                bool folded = pem_headers_end_empty(v, at);
                while (at < v.size()) {
                    auto line = pem_line(v, at);
                    auto content = v.substr(line.begin, line.end - line.begin);
                    if (pem_trim(content).empty()) {
                        if (folded) {
                            at = line.next;
                        }
                        break;
                    }
                    if (folded && (content[0] == ' ' || content[0] == '\t')) {
                        if (headers.empty()) {
                            return unexpected<error>(pem_fail(v, errc::syntax, line.begin, "a header line going on from no header"));
                        }
                        headers.back().second += content;
                        at = line.next;
                        continue;
                    }
                    size_t colon = content.find(':');
                    if (colon == std::string_view::npos || content.starts_with("-----")) {
                        break;
                    }
                    auto key = pem_trim(content.substr(0, colon));
                    if (key.empty()) {
                        return unexpected<error>(pem_fail(v, errc::syntax, line.begin, "a header without a name"));
                    }
                    if (key.starts_with("-----")) {
                        // " -----: x": a name the block would write as a
                        // boundary line, and no reader could read back
                        return unexpected<error>(pem_fail(v, errc::syntax, line.begin, "a header name that reads as a boundary line"));
                    }
                    headers.emplace_back(std::string(key), std::string(pem_trim(content.substr(colon + 1))));
                    at = line.next;
                }
            }
        }

        size_t end = pem_find_line(v, at, "-----END ");
        if (end == std::string_view::npos) {
            return unexpected<error>(pem_fail(v, errc::unexpected_end, v.size(), "no END line for BEGIN " + std::string(*label)));
        }

        // The base64 between, white space skipped anywhere: each run of
        // characters fed at its own offset, so that an error names its
        // place in the whole text. Written into the caller's room, sized
        // by the base64's bound
        const auto& codec = PemBase64;
        size_t bound = codec.max_decoded_size(end - at);
        auto out0 = room(context, bound);
        auto out = out0;
        auto out_end = out0 + bound;
        Radix<6>::decoding d;
        optional<error> e;
        for (size_t i = at; i < end;) {
            if (pem_space(v[i])) {
                ++i;
                continue;
            }
            // the run to the next white space, sixteen bytes a step
            namespace text_simd = sgcl::detail::text_simd;
            size_t j = size_t(text_simd::find_if(
                                  v.data() + i, v.data() + end,
#if defined(SGCL_TEXT_SIMD)
                                  [](text_simd::Bytes16 x) { return x.eq(' ') | x.in_range('\t', '\r'); },
#else
                                  nullptr,
#endif
                                  [](uint8_t b) { return pem_space(char(b)); })
                              - v.data());
            d.offset = i;
            auto p = v.data() + i;
            auto status = codec.feed(d, p, v.data() + j, out, out_end, e);
            if (status == FeedStatus::failed) {
                return unexpected<error>(pem_located(std::move(*e), v));
            }
            if (status == FeedStatus::room) {
                throw logic_error("sgcl::pem: a decoding ran out of the room its bound gave");
            }
            i = j;
        }
        d.offset = end;
        auto status = codec.finish(d, out, out_end, e);
        if (status == FeedStatus::failed) {
            return unexpected<error>(pem_located(std::move(*e), v));
        }
        if (status == FeedStatus::room) {
            throw logic_error("sgcl::pem: a decoding ran out of the room its bound gave");
        }

        auto end_label = pem_boundary(v, end, 9, "END");
        if (!end_label) {
            return unexpected<error>(std::move(end_label.error()));
        }
        if (*end_label != *label) {
            return unexpected<error>(pem_fail(v, errc::syntax, end + 9, "END " + std::string(*end_label) + " does not match BEGIN " + std::string(*label)));
        }
        PemBlock block;
        block.found = true;
        block.label = *label;
        block.size = size_t(out - out0);
        block.next = pem_line(v, end).next;
        return block;
    }
}
