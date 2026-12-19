//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the secret members of a token
// endpoint's answer (RFC 6749 §5.1's access_token and refresh_token, RFC
// 8628 §3.2's device_code) read out of the JSON text into wiping storage
// (RULES 3.17, DESIGN 1608).
//
// This scanner stands in for a reader encoding lacks: one over a
// string_view whose string token is decoded into the caller's storage.
// json::parse makes every string value a managed string (its escapes
// decoded into growing rooms), json::reader needs the text as a managed
// string or copies a stream's blocks into a managed block; none can hand a
// value to a crypto::secret_text without a managed copy. When encoding gains
// such a reader, read_token_json reads through it and this file goes.
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/secret.h>

#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::oauth2::detail {
    // Why a text was not cut: not a JSON object at its top level as far as
    // the scan reads it (a value cut has its escapes and UTF-8 checked
    // whole; the rest is json::parse's to check), a member named by `names`
    // whose value is neither a string nor null, a member named twice
    enum class CutFault : uint8_t {
        syntax,
        not_string,
        duplicate,
    };

    // values[k] is the string value of the member names[k] (empty when
    // absent or null); rest is the object's text without those members
    struct CutSecrets {
        crypto::secret_text values[3];
        string rest;
    };

    // The members of a JSON object's top level named in `names` (at most
    // three) cut out of its text: each one's string value decoded (its
    // escapes, its UTF-8 checked; a lone surrogate refused, as json::parse
    // refuses it) straight into a crypto::secret_text of its own, sized by
    // a counting pass first so no growth leaves a copy, and the text of the
    // object without those members and one comma beside each, a string
    // with no byte of them. A key is compared after its escapes are decoded
    // ("access_token" is access_token, as json::parse reads it).
    // Nested values are passed over by a count of their brackets outside
    // strings: no recursion (RULES 5), no limit of depth here (json::parse
    // of the rest holds its own). The grammar of everything else is the
    // parse of the rest's: the cut members are whole tokens at the top
    // level, so the rest is valid JSON exactly when the text was, the cut
    // members' values aside (each checked here). Costs: one pass over the
    // text, a second over each cut value, the rest copied once at its exact
    // size. Not constant time in the values' bytes (an escape branches), as
    // json::parse was not: the value came over the wire from the server
    // that made it
    SGCL_API expected<CutSecrets, CutFault> cut_secret_members(std::string_view text, span<const std::string_view> names);
}
