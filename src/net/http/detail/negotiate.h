//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/net/http/headers.h>
#include <sgcl/core/string.h>

#include <cstddef>
#include <string_view>

// Proactive negotiation (RFC 9110 §12): the lists of Accept, Accept-Language
// and Accept-Encoding read once, without a string made, and the best of what
// a server offers chosen. The fields of the name are read in order as one
// list (RFC 9110 §5.3); at most AcceptFieldMax bytes of them are looked at
// (more: as if there were none) and at most AcceptRangesMax elements, so a
// request costs O(field bytes + ranges x offers) whatever it sends.
namespace sgcl::inline v1::net::http::detail {
    inline constexpr size_t AcceptFieldMax = 8192;
    inline constexpr size_t AcceptRangesMax = 64;

    // One element of such a list: its value ("text/html", "en-GB", "br"),
    // its parameters (a media range's), its weight in thousandths
    struct AcceptRange {
        std::string_view value;
        std::string_view params;   // "level=1;charset=utf-8;q=0.5" as written after the value's ";", q among them; empty: none
        int q = 1000;
    };

    // The elements of the fields of the name, at most AcceptRangesMax; an
    // element whose q is no qvalue (RFC 9110 §12.4.2) is left out. The
    // count, or -1 when there is no such field, or the fields pass
    // AcceptFieldMax bytes (taken as none)
    SGCL_API int accept_ranges(const http::headers& h, std::string_view name, AcceptRange (&out)[AcceptRangesMax]) noexcept;

    // A qvalue: 0 to 1000, -1 for a text that is none
    SGCL_API int parse_qvalue(std::string_view v) noexcept;

    // The index of the best of the offered media types for the Accept
    // field (RFC 9110 §12.5.1): each offer weighed by the most specific
    // range matching it (type/subtype with parameters, then without, then
    // type/*, then */*), the heaviest offer above 0 chosen, the first
    // offered of equal weight; -1 for none. No field (or one past the
    // bound): the first offered
    SGCL_API int best_media(const http::headers& h, const std::string_view* offered, size_t n) noexcept;

    SGCL_API int best_media(const http::headers& h, const string* offered, size_t n) noexcept;

    // The index of the language tag chosen by RFC 4647 §3.4's lookup on
    // Accept-Language: the ranges by weight (heaviest first, equal ones in
    // their order, q=0 never), each matched exactly and then shortened by
    // its last subtag (and a single-letter subtag before it) until one of
    // the offered tags is it; "*" skipped (§3.4: nothing lookup can use).
    // -1 for none (the caller's default); no field: the first offered
    SGCL_API int best_language(const http::headers& h, const string* offered, size_t n) noexcept;

    // RFC 4647 §3.3.1's basic filtering on Accept-Language (RFC 9110
    // §12.5.4's matching of HTTP/1.1): the offers a range matches — the tag
    // itself, or a tag the range is a prefix of up to a "-", "*" any — each
    // weighed by its longest matching range's q, those above 0 into out
    // (their indices, heaviest first, equal ones in the offers' order; at
    // most 256 offers weighed); their count. No field: all, in order
    SGCL_API int best_languages(const http::headers& h, const string* offered, size_t n, int* out) noexcept;

    // The codings of precompressed variants a file has (bits) and the one
    // chosen for Accept-Encoding: the heaviest acceptable, br before zstd
    // before gzip at equal weight; identity (0) when none is acceptable, or
    // identity is named heavier than the best of them
    inline constexpr unsigned CodingBr = 1, CodingZstd = 2, CodingGzip = 4;

    SGCL_API unsigned best_coding(const http::headers& h, unsigned available) noexcept;

    // Accept-Encoding read once: each coding's weight (-1: not named and no
    // "*"), and which of them are acceptable at all
    struct CodingWeights {
        int br = -1, zstd = -1, gzip = -1, identity = -1;
        unsigned acceptable = 0;   // the codings of weight above 0
    };

    SGCL_API CodingWeights coding_weights(const http::headers& h) noexcept;

    // best_coding over weights read already
    SGCL_API unsigned choose_coding(const CodingWeights& w, unsigned available) noexcept;

    // The coding's name ("br", "zstd", "gzip") and file suffix (".br",
    // ".zst", ".gz")
    SGCL_API std::string_view coding_name(unsigned c) noexcept;

    SGCL_API std::string_view coding_suffix(unsigned c) noexcept;
}
