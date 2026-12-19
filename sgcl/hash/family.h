//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of hash (DESIGN 734, 786, 787, MIXINS.md §2–§3): a class is a
// member by one line in its body, `using families =
// sgcl::families<hash::family::hasher>;`, and its contract met, checked
// where it is passed (req::declares<T, hash::family::x>). Membership is
// nominal: a type with the methods and no line is refused. Both families are
// static — a hasher is called per key or per block, a consistent hash per
// key — so a function takes the full class, `req::declares<hash::family::
// hasher> auto&` where it updates one (`const …&` where it only reads the
// value), a template parameter where it makes its own; no interface value
// exists (DESIGN 786 Q1: one would cost a short key's one-shot five times
// over, and nothing in the library keeps a hasher it does not know). The
// shared code of the hashers is the provider hash::mixin::hasher<D> (the
// text forms of update, of, copy_from, of_file and their tasks); a
// consistent hash has none. No family implies another.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <concepts>
#include <cstddef>

namespace sgcl::inline v1::hash::detail {
    // The contracts, each a concept (a compound requirement left unsatisfied
    // in a constexpr variable's initializer crashes Apple clang's AST dump,
    // which tools/header_budget.py and tools/inline_audit.py read; DESIGN 763
    // point 1)
    template<class H>
    concept HasherContract = requires(H& h, const H& c, span<const byte> b) {
        { H::digest_size } -> std::convertible_to<size_t>;
        { h.update(b) };
        { c.value() };
        { c.digest() };
        { h.reset() };
    };

    template<class H>
    concept ConsistentHashContract = requires(H& h, const H& c, const string& s) {
        { h.add(s) };
        { h.remove(s) } -> std::same_as<bool>;
        { c.pick(s) } -> std::same_as<optional<string>>;
        { c.pick(s, size_t(2)) } -> std::same_as<vector<string>>;
        { c.size() } -> std::same_as<size_t>;
        { c.empty() } -> std::same_as<bool>;
        { c.nodes() };
        { c.clone() } -> std::same_as<H>;
    };
}

// The tags, each with its contract over the full class: what a function
// over `req::declares<hash::family::x> auto&` may call by name
namespace sgcl::inline v1::hash::family {
    // A hasher: digest_size, a constant of the class (the bytes of the
    // digest; crc's 8, its value in eight bytes); update(bytes), the class's
    // primitive, which takes bytes in and never fails; value(), the result in
    // its natural type (an integer or the digest's bytes), and the hasher
    // goes on; digest(), the same as big-endian bytes (array<byte,
    // digest_size>); reset(), as new (adler32, crc, crc32, crc32c, crc64,
    // crc64_iso, fnv32, fnv32a, fnv64, fnv64a, fnv128, fnv128a, maphash,
    // murmur3_32, murmur3_128, siphash, xxh32, xxh64, xxh3_64, xxh3_128; in
    // crypto sha1, sha224, sha256, sha384, sha512, sha512_256, sha3_224,
    // sha3_256, sha3_384, sha3_512, blake2b_512, blake2b_384, blake2b_256,
    // blake2s_256, blake2s_128, blake3, md5, hmac<H>, aes_cmac).
    // mixin::hasher gives the rest of the common shape over update(bytes)
    struct hasher {
        template<class T>
        static constexpr bool contract = detail::HasherContract<T>;
    };

    // A consistent hash of named nodes: add(node[, weight]) a node or its
    // new weight (a weight of each one's kind: rendezvous a double, ring a
    // whole number), remove(node) whether it was there, pick(key) the key's
    // node (none when there are no nodes), pick(key, count) its first count
    // nodes, size(), empty(), nodes() with their weights in the order they
    // were added, clone() a copy that changes on its own (rendezvous, ring)
    struct consistent_hash {
        template<class T>
        static constexpr bool contract = detail::ConsistentHashContract<T>;
    };
}
