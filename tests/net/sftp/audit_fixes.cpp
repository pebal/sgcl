//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The audit's findings of net::sftp's server (DESIGN 540, P8: net-ssh 5 and
// 13), each by what the unchanged module did wrong; only what the module had
// before the repairs is used, so that this file built against the old
// headers shows every case failing (audit_api.cpp: the options the repairs
// added).
//   - 5: the modes a client gives lose setuid, setgid (and a file's
//     sticky bit), and its chown is refused;
//   - 13: a request's walks cost one openat a component, not a walk from
//     the root each: a STAT costs about what one walk of its depth does.
#include <tests/net/sftp/audit_helpers.h>
#include <tests/common/linearity.h>
#include <src/io/detail/dir_walk.h>

#include <algorithm>
#include <fstream>

using namespace sgcl;
using namespace sgcl_sftp_audit;
namespace d = sgcl::net::sftp::detail;

// --- 5: modes and owners -------------------------------------------------------

TEST(SftpAuditFixes, ModesLoseTheirSpecialBits) {
    auto root = temp_root("modes");
    std::ofstream(root / "g") << "x";
    DiskSession s(root);
    // open: a new file's mode
    auto h = s.open("f", d::FxfWrite | d::FxfCreat, mode(04755));
    ASSERT_FALSE(h.empty());
    EXPECT_EQ(mode_of(root / "f") & 07000, 0u);
    // fsetstat on its handle
    EXPECT_EQ(s.status(d::FxpFsetstat, with_attrs(h, mode(04711))), uint32_t(d::FxOk));
    EXPECT_EQ(mode_of(root / "f"), 0711u);
    EXPECT_EQ(s.status(d::FxpClose, str(h)), uint32_t(d::FxOk));
    // setstat
    EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("g", mode(04755))), uint32_t(d::FxOk));
    EXPECT_EQ(mode_of(root / "g"), 0755u);
    EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("g", mode(01644))), uint32_t(d::FxOk));
    EXPECT_EQ(mode_of(root / "g"), 0644u);   // a file's sticky bit too
    // lsetstat@openssh.com
    d::Bytes ext;
    d::Writer w(ext);
    w.string("lsetstat@openssh.com").string("g");
    d::write_attrs(w, mode(04700));
    EXPECT_EQ(s.status(d::FxpExtended, ext), uint32_t(d::FxOk));
    EXPECT_EQ(mode_of(root / "g"), 0700u);
    // a directory keeps its sticky bit, not setgid
    EXPECT_EQ(s.status(d::FxpMkdir, with_attrs("dd", mode(03777))), uint32_t(d::FxOk));
    EXPECT_EQ(mode_of(root / "dd") & 06000, 0u);
    EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("dd", mode(03777))), uint32_t(d::FxOk));
    EXPECT_EQ(mode_of(root / "dd"), 01777u);
    fsys::remove_all(root);
}

// A client's chown refused: to another group of the server's user (which
// the system would allow the owner) as to anyone; to the owner and group the
// file has already, a no-op taken (as OpenSSH's sftp-server's chown of a
// file to itself)
TEST(SftpAuditFixes, ChownIsRefused) {
    auto root = temp_root("chown");
    std::ofstream(root / "g") << "x";
    fsys::permissions(root / "g", fsys::perms(0644));
    struct stat st {};
    ASSERT_EQ(::lstat((root / "g").c_str(), &st), 0);
    // another group the server's user is in: a chgrp the system takes from the owner
    gid_t groups[256];
    const int count = ::getgroups(256, groups);
    gid_t other = st.st_gid;
    for (int i = 0; i < count; ++i) {
        if (groups[i] != st.st_gid) {
            other = groups[i];
            break;
        }
    }
    DiskSession s(root);
    // the owner and group it has: nothing to change, taken (with the mode)
    d::Attrs same = owner(st.st_uid, st.st_gid);
    same.flags |= d::AttrPermissions;
    same.permissions = 0640;
    EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("g", same)), uint32_t(d::FxOk));
    EXPECT_EQ(mode_of(root / "g"), 0640u);
    auto h = s.open("g", d::FxfRead);
    ASSERT_FALSE(h.empty());
    EXPECT_EQ(s.status(d::FxpFsetstat, with_attrs(h, owner(st.st_uid, st.st_gid))), uint32_t(d::FxOk));
    // root's: refused
    EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("g", owner(0, 0))), uint32_t(d::FxPermissionDenied));
    if (other != st.st_gid) {
        EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("g", owner(st.st_uid, other))), uint32_t(d::FxPermissionDenied));
        EXPECT_EQ(s.status(d::FxpFsetstat, with_attrs(h, owner(st.st_uid, other))), uint32_t(d::FxPermissionDenied));
        d::Bytes ext;
        d::Writer w(ext);
        w.string("lsetstat@openssh.com").string("g");
        d::write_attrs(w, owner(st.st_uid, other));
        EXPECT_EQ(s.status(d::FxpExtended, ext), uint32_t(d::FxPermissionDenied));
        // the request refused whole: its mode not set either
        d::Attrs both = owner(st.st_uid, other);
        both.flags |= d::AttrPermissions;
        both.permissions = 0600;
        EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("g", both)), uint32_t(d::FxPermissionDenied));
        EXPECT_EQ(mode_of(root / "g"), 0640u);
        struct stat after {};
        ASSERT_EQ(::lstat((root / "g").c_str(), &after), 0);
        EXPECT_EQ(after.st_gid, st.st_gid);
    }
    fsys::remove_all(root);
}

// --- 13: the walks of a request -------------------------------------------------------

// STAT of a path 500 directories deep (about the deepest a name of
// FsMaxResolved bytes reaches on macOS) against a walk of the same depth
// made here, one fstatat and one openat a level (what the server's resolver
// and walks cost when each component's walk goes on from the one before):
// a fraction of its work, not tens of times it (each component walked from
// the root again, n²/2 openat; the figures below). Compared with that walk rather than with a shorter
// path, because a call on a directory deep down costs more than one near the
// root on macOS (the kernel's cost grows with the depth, in both alike).
// The work is counted (tests/common/linearity.h: instructions retired, the
// kernel's included, Options::kernel), not timed: the two wall-clock times
// of a loaded machine are not those of the same core
TEST(SftpAuditFixes, AStatCostsAWalkOfItsDepth) {
    constexpr size_t Depth = 500;
    auto root = temp_root("depth");
    ASSERT_TRUE(make_chain(root, Depth));
    DiskSession s(root);
    d::Bytes request;
    d::Writer w(request);
    w.u8(d::FxpStat).u32(7).string(chain_path(Depth));
    auto server = [&] {
        d::Bytes out;
        (void)s.core->handle(request.data(), request.size(), out);
        return out.size() >= 5 && out[4] == d::FxpAttrs;
    };
    auto walk = [&] {
        size_t levels = 0;
        int fd = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        for (size_t i = 0; i < Depth && fd >= 0; ++i) {
            struct stat st {};
            levels += ::fstatat(fd, "a", &st, AT_SYMLINK_NOFOLLOW) == 0;
            const int next = i + 1 < Depth ? ::openat(fd, "a", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
            ::close(fd);
            fd = next;
        }
        if (fd >= 0) {
            ::close(fd);
        }
        return levels;
    };
    ASSERT_TRUE(server());
    ASSERT_EQ(walk(), Depth);
    // Counted at 1024 levels, the STAT read 0.12 of the walk in Release
    // and 0.14 under ASan (Debug), the kernel's lookups outweighing the
    // server's own work in either; with the walks from the root (the old
    // code: a stand-in that ignores the kept directories) 38.5 and 39.3. One
    // bound for every build, 4: about 30 times the fixed code's figure and a
    // tenth of the old code's (2026-10-16, macOS 26, M2 Ultra). At 500
    // levels (names bounded by FsMaxResolved, review c1-g1 R2) the STAT
    // reads 0.0014 of the walk (0.052 against 36 ms nominal: the path told
    // in one fstatat; 2026-10-18, Release)
    constexpr double bound = 4;
    EXPECT_TIME_RATIO(walk, server, bound, linearity::Options{.repeats = 3, .kernel = true});
    remove_chain(root);
    fsys::remove_all(root);
}

// A request on a path longer than a name may be (review c1-g1 R2: on macOS
// each lookup d levels deep costs O(d) in the kernel, so the descriptor walk
// of a path past PATH_MAX cost O(d^2): one STAT of 2000 levels, a 4 KB
// packet, ~107 ms) is refused before any system call: ENAMETOOLONG (no such
// file), the walk's system calls not one more, on a chain past PATH_MAX
// that is there; one within the bound is answered
TEST(SftpAuditFixes, ARequestPastPathMaxIsRefusedFirst) {
    const size_t depth = io::detail::FsMaxResolved / 2 + 100;   // past FsMaxResolved bytes
    auto root = temp_root("too_long");
    ASSERT_TRUE(make_chain(root, depth));
    DiskSession s(root);
    const std::string deep = chain_path(depth);
    const uint64_t before = io::detail::dir_walk_calls.load();
    EXPECT_EQ(s.status(d::FxpStat, str(deep)), uint32_t(d::FxNoSuchFile));
    EXPECT_EQ(s.status(d::FxpLstat, str("/" + deep)), uint32_t(d::FxNoSuchFile));
    EXPECT_EQ(s.status(d::FxpOpendir, str(deep)), uint32_t(d::FxNoSuchFile));
    EXPECT_EQ(s.status(d::FxpMkdir, with_attrs(deep + "/x", d::Attrs{})), uint32_t(d::FxNoSuchFile));
    EXPECT_EQ(s.status(d::FxpRealpath, str(deep)), uint32_t(d::FxNoSuchFile));
    EXPECT_EQ(s.status(d::FxpRmdir, str(deep)), uint32_t(d::FxNoSuchFile));
    EXPECT_EQ(io::detail::dir_walk_calls.load(), before);
    const std::string within = chain_path((io::detail::FsMaxResolved - 1) / 2);
    EXPECT_EQ(s.call(d::FxpStat, str(within))[0], d::FxpAttrs);
    remove_chain(root);
    fsys::remove_all(root);
}

// --- module review X3: times version 3 cannot carry -----------------------------

namespace {
    // A STAT, LSTAT or FSTAT answer's attributes
    d::Attrs attrs_of(const d::Bytes& answer) {
        d::Attrs a;
        EXPECT_EQ(answer[0], d::FxpAttrs);
        if (answer[0] == d::FxpAttrs) {
            d::Reader r(answer.data() + 5, answer.size() - 5);
            EXPECT_TRUE(d::read_attrs(r, a));
        }
        return a;
    }

    bool set_times(const fsys::path& p, int64_t seconds) {
        struct timeval tv[2] = {{time_t(seconds), 0}, {time_t(seconds), 0}};
        return ::utimes(p.c_str(), tv) == 0;
    }
}

// SFTP version 3 carries a file's times as uint32 seconds since 1970
// (draft-ietf-secsh-filexfer-02 §5), both under one flag (ACMODTIME). A
// time outside [0, 2^32 - 1] went out clamped (2^32 as 2^32 - 1, -1 as 0)
// with the flag set: a date the file does not have. Now such an entry goes
// without its times, the flag clear, in STAT, LSTAT, FSTAT and a listing,
// whose long name shows "?" for the date. 2^32 - 1 still fits. OpenSSH's
// sftp-server (10.2p1, run as the oracle over stdin) sends the times' low
// 32 bits with the flag set: 2^32 as 0, -1 as 4294967295, 2^33 + 5 as 5;
// the difference is deliberate (the page names it)
TEST(SftpAuditFixes, ATimeVersion3CannotCarryGoesWithoutTheTimes) {
    auto root = temp_root("times");
    struct Case {
        const char* name;
        int64_t seconds;
        bool fits;
    };
    const Case cases[] = {
        {"t_max", int64_t(UINT32_MAX), true},
        {"t_over", int64_t(UINT32_MAX) + 1, false},
        {"t_neg", -1, false},
        {"t_zero", 0, true},
    };
    for (const auto& c : cases) {
        std::ofstream(root / c.name) << "x";
        ASSERT_TRUE(set_times(root / c.name, c.seconds)) << c.name;
    }
    {
        DiskSession s(root);
        for (const auto& c : cases) {
            for (uint8_t op : {uint8_t(d::FxpStat), uint8_t(d::FxpLstat)}) {
                const d::Attrs a = attrs_of(s.call(op, str(c.name)));
                EXPECT_EQ(bool(a.flags & d::AttrAcModTime), c.fits) << c.name << " op " << int(op);
                EXPECT_EQ(a.flags & d::AttrSize, uint32_t(d::AttrSize)) << c.name;
                if (c.fits) {
                    EXPECT_EQ(a.atime, uint32_t(c.seconds)) << c.name;
                    EXPECT_EQ(a.mtime, uint32_t(c.seconds)) << c.name;
                }
            }
            const std::string h = s.open(c.name, d::FxfRead);
            ASSERT_FALSE(h.empty()) << c.name;
            const d::Attrs a = attrs_of(s.call(d::FxpFstat, str(h)));
            EXPECT_EQ(bool(a.flags & d::AttrAcModTime), c.fits) << c.name << " fstat";
            if (c.fits) {
                EXPECT_EQ(a.mtime, uint32_t(c.seconds)) << c.name;
            }
            EXPECT_EQ(s.status(d::FxpClose, str(h)), uint32_t(d::FxOk));
        }
        // the listing: each entry's attributes and long name
        auto o = s.call(d::FxpOpendir, str("."));
        ASSERT_EQ(o[0], d::FxpHandle);
        d::Reader hr(o.data() + 5, o.size() - 5);
        const std::string dh(hr.string().view());
        size_t seen = 0;
        for (;;) {
            auto r = s.call(d::FxpReaddir, str(dh));
            if (r[0] != d::FxpName) {
                break;
            }
            d::Reader rd(r.data() + 5, r.size() - 5);
            const uint32_t count = rd.u32();
            for (uint32_t i = 0; i < count; ++i) {
                const std::string name(rd.string().view());
                const std::string longname(rd.string().view());
                d::Attrs a;
                ASSERT_TRUE(d::read_attrs(rd, a));
                for (const auto& c : cases) {
                    if (name != c.name) {
                        continue;
                    }
                    ++seen;
                    EXPECT_EQ(bool(a.flags & d::AttrAcModTime), c.fits) << name;
                    if (c.fits) {
                        EXPECT_EQ(a.mtime, uint32_t(c.seconds)) << name;
                    } else {
                        EXPECT_NE(longname.find("           ? " + name), std::string::npos) << longname;
                    }
                }
                if (name == "t_max") {
                    // 4294967295 s: 2106-02-07 06:28:15 UTC
                    EXPECT_NE(longname.find("Feb  7 06:28 t_max"), std::string::npos) << longname;
                }
            }
        }
        EXPECT_EQ(seen, std::size(cases));
        EXPECT_EQ(s.status(d::FxpClose, str(dh)), uint32_t(d::FxOk));
    }
    fsys::remove_all(root);
}
