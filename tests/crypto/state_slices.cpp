//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// DESIGN 1069: jwk_set::keys() is a copy of the keys at the call, in a
// buffer of its own, which outlives the set and its growth. Before 1069 it
// was a slice of the set's vector, whose keys the vector destroyed when the
// set went (a temporary set: at the end of the expression; a set in a
// managed object: in its sweep, on the sweeping thread) or grew past its
// capacity (the moved-from keys destroyed): null handles under the slice.
// The keys are RFC 7515 Appendix A.1's and A.2's kids on oct keys of the
// same bytes as A.1's.
#include <tests/types.h>

#include <sgcl/crypto/jose.h>

using namespace sgcl;
using namespace sgcl::crypto;

namespace {
    constexpr const char* Set = R"({"keys":[)"
                                R"({"kty":"oct","kid":"one","k":"AyM1SysPpbyDfgZld3umj1qzKObwVMkoqQ-EstJQLr_T-1qS0gZH75aKtMN3Yj0iPS4hcgUuTwjAzZr1Z9CAow"},)"
                                R"({"kty":"oct","kid":"two","k":"AyM1SysPpbyDfgZld3umj1qzKObwVMkoqQ-EstJQLr_T-1qS0gZH75aKtMN3Yj0iPS4hcgUuTwjAzZr1Z9CAow"}]})";

    void collect_all() {
        collector::clear_stack();
        collector::force_collect(true);
        collector::force_collect(true);
    }

    SGCL_NOINLINE slice<const jose::jwk> keys_of_a_dropped_set() {
        auto s = jose::jwk_set::parse(string(Set));
        EXPECT_TRUE(s);
        return s ? s->keys() : slice<const jose::jwk>();
    }
}

TEST(StateSlices_Tests, JwkSetKeysOutliveTheSet) {
    auto s = keys_of_a_dropped_set();
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].kid(), "one");
    EXPECT_EQ(s[1].kid(), "two");
}

TEST(StateSlices_Tests, JwkSetKeysOutliveTheSetsGrowth) {
    auto set = jose::jwk_set::parse(string(Set));
    ASSERT_TRUE(set);
    auto s = set->keys();
    for (int i = 0; i < 16; ++i) {   // past any capacity the parse left
        set->push_back((*set)[0]);
    }
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].kid(), "one");
    EXPECT_EQ(s[1].kid(), "two");
    EXPECT_EQ(set->keys().size(), 18u);
    EXPECT_FALSE(jose::jwk_set().keys().owner());
}
