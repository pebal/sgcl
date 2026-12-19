//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory of a session's open directory handles (module review D1, DESIGN
// 1007): a client opening one large directory as many times as the handles'
// limit lets it. The fixed server keeps each handle's names alone, within
// the session's listing budget; the old one held every handle's whole
// listing with its attributes. Apart from units.cpp so that the old code's
// check compiles this file alone against the old headers: the budget is set
// only where server_options has it.
#include <tests/types.h>
#include <src/net/ssh/detail/wire.h>
#include <src/net/sftp/detail/server_core.h>
#include <tests/net/sftp/tree_helpers.h>
#include <tests/common/memory_meter.h>
#include <sgcl/net/sftp.h>

#include <cstdio>
#include <optional>
#include <string>

using namespace sgcl;
namespace d = sgcl::net::sftp::detail;

namespace {
    // The budget of the test: 64 KiB, eight listings of 1000 names of 8
    // bytes, two of 4000
    constexpr size_t Budget = size_t(64) << 10;

    // A tree whose directory "big" holds n empty files e000000 .. (seven
    // characters: eight bytes a name with its separator)
    io::fs big_directory(size_t n) {
        io::fs t = sftp_test::memory_tree();
        EXPECT_TRUE(t.mkdir_all("big"));
        char name[32];
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(name, sizeof name, "big/e%06zu", i);
            EXPECT_TRUE(t.write_file(name, sgcl::string()));
        }
        return t;
    }

    // OPENDIR "/big" as many times as the handles' limit (256) allows,
    // nothing closed; the handles opened
    size_t open_all(const io::fs& tree) {
        net::sftp::server_options o;
        [](auto& opts) {
            if constexpr (requires { opts.max_listing_bytes; }) {
                opts.max_listing_bytes = Budget;
            }
        }(o);
        std::optional<d::ServerCore> core;   // on the stack: it holds the tree's tracked words
        core.emplace(tree, o, sgcl::string());
        d::Bytes init, out;
        d::Writer iw(init);
        iw.u8(d::FxpInit).u32(3);
        EXPECT_TRUE(core->handle(init.data(), init.size(), out));
        size_t opened = 0;
        for (uint32_t id = 1; id <= 256; ++id) {
            d::Bytes p;
            d::Writer w(p);
            w.u8(d::FxpOpendir).u32(id).string("/big");
            out.clear();
            EXPECT_TRUE(core->handle(p.data(), p.size(), out));
            opened += out.size() > 4 && out[4] == d::FxpHandle;
        }
        return opened;
    }
}

// The unit is a name of the directory. 256 OPENDIRs of it held at once:
// the old code kept 256 listings of n entries with their attributes, 256 x
// 64 bytes a name as allocated (an entry: a short name and its attributes;
// 16777 bytes a unit measured on 6c5115d11, peak and allocated alike). The
// fixed one holds what the budget admits (eight listings at n = 1000, two
// at 4000: the same 64 KiB), the peak growing only by the one listing read
// and refused (8 bytes a name); every OPENDIR reads its names, refused or
// not: 256 x 8 bytes allocated a name, under 4096. The figures printed
TEST(SftpListingMemory, OpendirOfALargeDirectoryStaysWithinTheBudget) {
    auto gen = [](size_t n) {
        return big_directory(n);
    };
    auto f = [](const io::fs& tree) {
        return open_all(tree);
    };
    const auto r = memory_linearity::measure(gen, f,
                                             memory_linearity::Options{.n = 1000,
                                                                       .peak_per_unit = 64,
                                                                       .allocated_per_unit = 4096,
                                                                       .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("%s", r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
    // what the budget admitted at each size: eight listings, then two
    EXPECT_EQ(open_all(big_directory(1000)), 8u);
    EXPECT_EQ(open_all(big_directory(4000)), 2u);
}
