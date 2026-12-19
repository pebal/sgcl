//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// hash: the family of the consistent hashes of nodes (DESIGN 655, 787:
// hash::family::consistent_hash, nominal): rendezvous and ring, a tag with
// its contract and no provider. A function of the program's over either
// through the family's form gives what each one's own methods give.
#include <tests/types.h>
#include <sgcl/hash/consistent.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/hash/family.h>

#include <type_traits>

using namespace sgcl;

namespace {
    // The program's own with some of the methods and no line: no member
    struct ProgramNodes {
        void add(const string&, double = 1.0) {}
        bool remove(const string&) noexcept { return false; }
        optional<string> pick(const string&) const noexcept { return nullopt; }
    };

    // Any member, through the family's form
    optional<string> owner(const req::declares<hash::family::consistent_hash> auto& nodes, const string& key) {
        return nodes.pick(key);
    }
}

static_assert(req::declares<hash::rendezvous, hash::family::consistent_hash>);
static_assert(req::declares<hash::ring, hash::family::consistent_hash>);
static_assert(req::declares<const hash::ring&, hash::family::consistent_hash>);
static_assert(!req::declares<ProgramNodes, hash::family::consistent_hash>);
static_assert(!req::declares<hash::crc32, hash::family::consistent_hash>);
static_assert(!req::declares<int, hash::family::consistent_hash>);
static_assert(sizeof(hash::rendezvous) == 8 && sizeof(hash::ring) == 8);
static_assert(std::is_nothrow_copy_constructible_v<hash::ring>);

TEST(HashFamiliesErrors_Tests, AnyConsistentHashThroughTheFamilysForm) {
    hash::rendezvous r;
    hash::ring g;
    // No nodes: none
    EXPECT_FALSE(owner(r, "k").has_value());
    EXPECT_FALSE(owner(g, "k").has_value());
    for (const char* n : {"a", "b", "c"}) {
        r.add(n);
        g.add(n);
    }
    for (const char* k : {"", "k", "user:42", "x"}) {
        EXPECT_EQ(owner(r, k), r.pick(k));
        EXPECT_EQ(owner(g, k), g.pick(k));
    }
    // One node: every key's
    hash::ring one;
    one.add("only");
    EXPECT_EQ(owner(one, "anything"), optional<string>(string("only")));
}
