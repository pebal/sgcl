//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The rows of the rules lint's G2 in net's own sources (package 1213, DESIGN
// 545, 1213): ip_set's walks over its trie, bounded by the 128 bits of an
// address and marked so, at their deepest on a thread of exactly 128 KB
// (tests/common/small_stack.h); a blob URL's origin read without a call
// back; gRPC reflection's look for a symbol in nested messages by a loop, 97
// messages deep (under protobuf's default nesting of 100) on the same stack.
#include <tests/types.h>
#include <tests/common/small_stack.h>
#include <sgcl/encoding/protobuf.h>
#include <sgcl/net/net.h>
#include <sgcl/net/url.h>
#include <src/net/grpc/detail/reflection.h>

#include <cstdio>
#include <string>
#if defined(__APPLE__)
#include <pthread.h>
#endif

using namespace sgcl;

namespace {
    // The bytes of this thread's stack in use at the deepest point of f: the
    // stack under this frame painted (1 KB left below it), f run, the
    // lowest byte changed found. 0 where the platform's stack bounds are
    // not read here (macOS only)
    template<class F>
    size_t stack_used(F&& f) {
#if defined(__APPLE__)
        char* top = static_cast<char*>(pthread_get_stackaddr_np(pthread_self()));
        char* low = top - pthread_get_stacksize_np(pthread_self());
        volatile char here = 0;
        char* end = const_cast<char*>(&here) - 1024;
        for (volatile char* p = low; p < end; ++p) {
            *p = char(0xA5);
        }
        f();
        volatile char* p = low;
        while (p < end && *p == char(0xA5)) {
            ++p;
        }
        return size_t(top - const_cast<char*>(p));
#else
        f();
        return 0;
#endif
    }

    // The address whose first k - 1 bits are `fill` and the k-th is not,
    // the rest zero, as a network of its own (a /128: two such never make a
    // network whole, so the set merges none)
    net::ip_network turned(int k, bool fill) {
        array<uint8_t, 16> b = {};
        for (int i = 0; i < k; ++i) {
            const bool one = i < k - 1 ? fill : !fill;
            if (one) {
                b[size_t(i >> 3)] |= uint8_t(0x80 >> (i & 7));
            }
        }
        return net::ip_network(net::ip_address::v6(b), 128);
    }

    // The addresses turned off the path of all bits `fill` at every one of
    // the 128 levels: a node of two children at each level but the last
    // (the address itself left out, which would make a /127 whole with its
    // sibling), so that each walk goes down 128 levels (to_string and
    // networks along the left, == along the right)
    net::ip_set path_set(bool fill) {
        net::ip_set s;
        for (int k = 1; k <= 128; ++k) {
            s.add(turned(k, fill));
        }
        return s;
    }
}

TEST(NetRecursionRows, IpSetWalksAt128LevelsOnASmallStack) {
    size_t zeros_n = 0, ones_n = 0, after_cover = 0;
    std::string first, last, text_head;
    bool zeros_same = false, ones_same = false, differ = true;
    size_t used = 0, shallow = 0;
    small_stack::on_stack([&] {
        (void)path_set(false).networks();   // the thread's first managed objects made before the measure: the engine's own work on the stack is not the walks'
        shallow = stack_used([&] {   // the same walks over one network, for the walks' own share
            net::ip_set one;
            one.add(net::ip_network("10.0.0.0/8"));
            (void)one.networks();
            (void)one.to_string();
            (void)(one == one);
        });
        used = stack_used([&] {
            const net::ip_set zeros = path_set(false), zeros2 = path_set(false);
            net::ip_set ones = path_set(true);
            const net::ip_set ones2 = path_set(true);
            const auto nz = zeros.networks();
            zeros_n = nz.size();
            first = std::string(nz.front().to_string().as_string_view());
            last = std::string(nz.back().to_string().as_string_view());
            ones_n = ones.networks().size();
            text_head = std::string(zeros.to_string().as_string_view()).substr(0, 8);
            zeros_same = zeros == zeros2;
            ones_same = ones == ones2;
            differ = zeros == ones;
            ones.add(net::ip_network("::/0"));   // every node under the root given back
            after_cover = ones.networks().size();
        });
    }, 128 * 1024);
    std::printf("ip_set walks, 128 levels: %zu bytes of the 128 KB stack used, one network %zu\n", used, shallow);   // the marks' measure (RULES §5)
    EXPECT_EQ(zeros_n, 128u);
    EXPECT_EQ(ones_n, 128u);
    EXPECT_EQ(first, "::1/128");    // by address: the last bit turned first
    EXPECT_EQ(last, "8000::/128");
    EXPECT_EQ(text_head, "::1/128,");
    EXPECT_TRUE(zeros_same);
    EXPECT_TRUE(ones_same);
    EXPECT_FALSE(differ);
    EXPECT_EQ(after_cover, 1u);
}

// A blob URL's origin is the origin of the http or https URL its path holds,
// "null" for any other or for none (the URL Standard's origin, §4.4: a blob
// in a blob is "null")
TEST(NetRecursionRows, BlobOrigins) {
    EXPECT_EQ(net::url("blob:https://example.org:8443/uuid").origin(), "https://example.org:8443");
    EXPECT_EQ(net::url("blob:http://a.test/x").origin(), "http://a.test");
    EXPECT_EQ(net::url("blob:blob:https://a.test/x").origin(), "null");
    EXPECT_EQ(net::url("blob:ftp://a.test/x").origin(), "null");
    EXPECT_EQ(net::url("blob:not a url").origin(), "null");
    EXPECT_EQ(net::url("https://a.test/x").origin(), "https://a.test");
}

// A symbol in messages nested 97 deep (the file and an enum around them,
// under protobuf's nesting of 100), decoded from the program's
// descriptor bytes, found on a thread of 128 KB; a nested enum; what the
// path does not reach, and a name that only begins one
TEST(NetRecursionRows, ReflectionSymbolsInDeepMessages) {
    namespace gd = sgcl::net::grpc::detail;
    std::string symbol = "p.m0";
    tracked_ptr<gd::DescMessage> inner;
    for (int k = 96; k >= 1; --k) {
        tracked_ptr<gd::DescMessage> m = make_tracked<gd::DescMessage>();
        m->name = string("m" + std::to_string(k));
        if (inner) {
            m->nested_type.push_back(inner);
        } else {
            gd::DescName e;
            e.name = "Kind";
            m->enum_type.push_back(e);
        }
        inner = m;
    }
    for (int k = 1; k <= 96; ++k) {
        symbol += ".m" + std::to_string(k);
    }
    gd::DescFile f;
    f.package = "p";
    gd::DescMessage top;
    top.name = "m0";
    top.nested_type.push_back(inner);
    gd::DescMessage other;
    other.name = "m";
    f.message_type.push_back(other);
    f.message_type.push_back(top);
    const auto bytes = encoding::protobuf::encode(f);
    bool decoded = false, deep = false, kind = false, beyond = true, prefix = true, partial = true, middle = false;
    small_stack::on_stack([&] {
        auto back = encoding::protobuf::decode<gd::DescFile>(bytes);
        decoded = bool(back);
        if (!back) {
            return;
        }
        deep = gd::declares(*back, symbol);
        kind = gd::declares(*back, symbol + ".Kind");
        beyond = gd::declares(*back, symbol + ".m97");
        prefix = gd::declares(*back, symbol + "x");
        partial = gd::declares(*back, "p.m0.m2");
        middle = gd::declares(*back, "p.m0.m1.m2");
    }, 128 * 1024);
    ASSERT_TRUE(decoded);
    EXPECT_TRUE(deep);
    EXPECT_TRUE(kind);
    EXPECT_FALSE(beyond);
    EXPECT_FALSE(prefix);
    EXPECT_FALSE(partial);
    EXPECT_TRUE(middle);
}
