//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::sftp's server on any requests, over a tree in memory (io::memory_fs
// with the old test tree's limits, a few files, directories and symlinks
// made first): the input a sequence of packets, each a 2-byte length and its
// type, id and fields, after the INIT; the first byte picks a read-only
// server (bit 0), an authorize hook that refuses every change (bit 1) and
// one that maps every name under "home/" (bit 2). What must hold:
//   - every request is answered (or the session ended for a packet that
//     cannot be read) with one packet whose length is its own, of an answer's
//     type, echoing the request's id;
//   - a read-only server's tree, and one whose hook refuses every change,
//     is never changed;
//   - with the hook that maps every name under "home/", nothing outside
//     "home" is changed or read (the client's links stay in its area, the
//     server's calls follow none): the top of the tree and etc/passwd as
//     they were, and no READ answers its bytes;
//   - the names the hook is given are valid names of the tree;
//   - the handles held never pass the limit.
// The tree is the harness's own: the bytes its files hold (up to 16 MB a
// file, filled where a WRITE lands past the end or a SETSTAT sets a size,
// as a disk's file would be sparse) are bounded by its budget (FuzzBudget:
// a 4-byte WRITE at 3 MB made a file of 3 MB before it, 2026-10-13); the
// server's own memory is held to the parser's bound.
#include <sgcl/net/sftp.h>
#include <src/txt/tab_writer_state.h>
#include <src/net/sftp/detail/server_core.h>
#include <src/net/sftp/detail/protocol.h>
#include <tests/net/sftp/tree_helpers.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <cstring>

namespace {
    using namespace sgcl;
    namespace d = sgcl::net::sftp::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool reads_only(io::fs_op op) {
        return op == io::fs_op::stat || op == io::fs_op::read || op == io::fs_op::read_dir || op == io::fs_op::read_link;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    net::sftp::server_options o;
    o.read_only = data[0] & 1;
    o.max_handles = 8;
    const bool refuse_changes = data[0] & 2;
    if (refuse_changes) {
        o.authorize = [](const net::sftp::access& a) {
            check(io::detail::valid_fs_name(a.name.as_string_view()));
            return reads_only(a.op) ? decision<string>::allow() : decision<string>::deny("read only here");
        };
    } else if (data[0] & 4) {
        o.authorize = [](const net::sftp::access& a) {
            check(io::detail::valid_fs_name(a.name.as_string_view()));
            return decision<string>::replace(a.name.as_string_view() == "." ? string("home") : string("home/" + a.name.str()));
        };
    }
    io::fs tree = sftp_test::memory_tree(sftp_test::FuzzBudget);
    sftp_test::put(tree, "home/f", "hello");
    sftp_test::put(tree, "etc/passwd", "root");
    (void)tree.mkdir(string("empty"));
    (void)tree.symlink(string("../etc"), string("home/up"));
    (void)tree.symlink(string("/home/f"), string("abs"));
    (void)tree.symlink(string("loop"), string("loop"));
    d::ServerCore core(tree, o, string("fuzz"));
    d::Bytes out;
    d::Bytes init = {d::FxpInit, 0, 0, 0, 3};
    check(core.handle(init.data(), init.size(), out));
    const size_t before = tree.read_dir(string(".")).value().size();
    bool read_root = false;
    const uint8_t* p = data + 1;
    size_t n = size - 1;
    while (n >= 2) {
        size_t len = size_t(p[0]) << 8 | p[1];
        p += 2;
        n -= 2;
        if (len > n) {
            len = n;
        }
        out.clear();
        bool go = core.handle(p, len, out);
        if (!go) {
            break;
        }
        // one answer, framed, of an answer's type, with the request's id
        check(out.size() >= 9);
        check(d::load32(out.data()) == out.size() - 4);
        const uint8_t t = out[4];
        check(t == d::FxpStatus || t == d::FxpHandle || t == d::FxpData || t == d::FxpName || t == d::FxpAttrs || t == d::FxpExtendedReply);
        check(len >= 5 && std::memcmp(out.data() + 5, p + 1, 4) == 0);
        check(core.open_handles() <= 8);
        if (t == d::FxpData && out.size() >= 13 + 4) {
            const uint32_t dn = d::load32(out.data() + 9);
            if (dn == 4 && std::memcmp(out.data() + 13, "root", 4) == 0) {
                read_root = true;   // etc/passwd's bytes (no file under home holds them unless written there)
            }
        }
        p += len;
        n -= len;
    }
    if (o.read_only || refuse_changes) {
        check(tree.read_dir(string(".")).value().size() == before);
        auto f = tree.lstat(string("home/f"));
        check(f && f->size == 5);
    }
    if (!o.read_only && !refuse_changes && (data[0] & 4)) {
        check(tree.read_dir(string(".")).value().size() == before);
        auto pw = tree.read_text(string("etc/passwd"));
        check(pw && pw->as_string_view() == "root");
        check(!read_root);
    }
    return 0;
}
