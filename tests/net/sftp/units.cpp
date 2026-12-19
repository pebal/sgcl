//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::sftp without a connection: the attributes both ways, the status codes
// and their errno values, the resolver against a tree in memory (every way
// out tried: "..", absolute paths, symlinks absolute and relative, chains
// and loops of them, NULs), and the server's requests over that tree
// (INIT first, every request, the handles' limit, a read-only server,
// malformed packets); the disk's tree refusing a symlink put in place of a
// directory after the resolver walked it.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/net/hook_throw.h>
#include <src/net/ssh/detail/wire.h>
#include <src/net/sftp/detail/server_core.h>
#include <tests/net/sftp/tree_helpers.h>
#include <sgcl/net/sftp.h>
#include <sgcl/core/collector.h>
#include <src/io/detail/dir_walk.h>

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <fstream>
#include <string>
#include <unistd.h>
#include <cstdio>
#include <vector>

using namespace sgcl;
namespace d = sgcl::net::sftp::detail;

namespace {
    // Requests built and their answers read, against a server over a tree
    // in memory
    struct Session {
        std::optional<d::ServerCore> core;   // on the stack: it holds the tree's tracked words
        d::Tree* fs;
        uint32_t id = 1;

        explicit Session(net::sftp::server_options o = {}, const sgcl::string& user = {}, const io::fs& tree = sftp_test::memory_tree()) {
            core.emplace(tree, o, user);
            fs = &core->tree();
            d::Bytes init, out;
            d::Writer w(init);
            w.u8(d::FxpInit).u32(3);
            EXPECT_TRUE(core->handle(init.data(), init.size(), out));
        }

        // A request's answer: its type and payload after the id
        d::Bytes call(uint8_t type, const d::Bytes& fields) {
            d::Bytes p, out;
            d::Writer w(p);
            w.u8(type).u32(id++);
            w.raw(fields.data(), fields.size());
            EXPECT_TRUE(core->handle(p.data(), p.size(), out));
            EXPECT_GE(out.size(), 9u);
            EXPECT_EQ(d::load32(out.data()), out.size() - 4);
            return d::Bytes(out.begin() + 4, out.end());
        }

        uint32_t status(uint8_t type, const d::Bytes& fields) {
            auto r = call(type, fields);
            EXPECT_EQ(r[0], d::FxpStatus);
            return d::load32(r.data() + 5);
        }

        static d::Bytes str(std::string_view s) {
            d::Bytes b;
            d::Writer w(b);
            w.string(s);
            return b;
        }

        static d::Bytes two(std::string_view a, std::string_view b) {
            d::Bytes x;
            d::Writer w(x);
            w.string(a).string(b);
            return x;
        }

        std::string handle(std::string_view path, uint32_t pflags) {
            d::Bytes f;
            d::Writer w(f);
            w.string(path).u32(pflags);
            d::write_attrs(w, d::Attrs{});
            auto r = call(d::FxpOpen, f);
            if (r[0] != d::FxpHandle) {
                return "";
            }
            d::Reader rd(r.data() + 5, r.size() - 5);
            return std::string(rd.string().view());
        }

        // A status's code and message: "code message"
        std::string status_text(uint8_t type, const d::Bytes& fields) {
            auto r = call(type, fields);
            if (r[0] != d::FxpStatus) {
                return "type " + std::to_string(r[0]);
            }
            d::Reader rd(r.data() + 5, r.size() - 5);
            const uint32_t c = rd.u32();
            return std::to_string(c) + " " + std::string(rd.string().view());
        }

        // A READ's bytes, or "status N"
        std::string read(const std::string& h, uint64_t offset, uint32_t len) {
            d::Bytes f;
            d::Writer w(f);
            w.string(h).u64(offset).u32(len);
            auto r = call(d::FxpRead, f);
            if (r[0] != d::FxpData) {
                return "status " + std::to_string(d::load32(r.data() + 5));
            }
            d::Reader rd(r.data() + 5, r.size() - 5);
            return std::string(rd.string().view());
        }

        uint32_t write(const std::string& h, uint64_t offset, std::string_view data) {
            d::Bytes f;
            d::Writer w(f);
            w.string(h).u64(offset).string(data);
            return status(d::FxpWrite, f);
        }

        uint32_t set_size(std::string_view path, uint64_t size) {
            d::Bytes f;
            d::Writer w(f);
            w.string(path);
            d::Attrs a;
            a.flags = d::AttrSize;
            a.size = size;
            d::write_attrs(w, a);
            return status(d::FxpSetstat, f);
        }

        std::string name_of(uint8_t type, std::string_view path) {
            auto r = call(type, str(path));
            if (r[0] != d::FxpName) {
                return "status " + std::to_string(d::load32(r.data() + 5));
            }
            d::Reader rd(r.data() + 5, r.size() - 5);
            rd.u32();
            return std::string(rd.string().view());
        }
    };
}

TEST(SftpUnits, AttributesRoundTrip) {
    d::Attrs a;
    a.flags = d::AttrSize | d::AttrUidGid | d::AttrPermissions | d::AttrAcModTime;
    a.size = 1234567890123ull;
    a.uid = 501;
    a.gid = 20;
    a.permissions = S_IFREG | 0640;
    a.atime = 1700000000;
    a.mtime = 1700000001;
    d::Bytes b;
    d::Writer w(b);
    d::write_attrs(w, a);
    d::Reader r(b.data(), b.size());
    d::Attrs back;
    ASSERT_TRUE(d::read_attrs(r, back));
    EXPECT_TRUE(r.done());
    EXPECT_EQ(back.size, a.size);
    EXPECT_EQ(back.permissions, a.permissions);
    auto info = d::info_of(back, "x");
    EXPECT_TRUE(info.is_regular());
    EXPECT_EQ(unsigned(info.mode), 0640u);
    EXPECT_EQ(info.modified, io::file_time(std::chrono::seconds(1700000001)));
    // extended pairs are passed over; a count past 1024 refused
    d::Bytes e;
    d::Writer ew(e);
    ew.u32(d::AttrExtended).u32(2).string("a").string("b").string("c").string("d");
    d::Reader er(e.data(), e.size());
    EXPECT_TRUE(d::read_attrs(er, back));
    EXPECT_TRUE(er.done());
    d::Bytes many;
    d::Writer mw(many);
    mw.u32(d::AttrExtended).u32(5000);
    d::Reader mr(many.data(), many.size());
    EXPECT_FALSE(d::read_attrs(mr, back));
    // the times of a set_stat: one alone takes the other from the file
    net::sftp::file_info cur;
    cur.accessed = io::file_time(std::chrono::seconds(100));
    net::sftp::attributes at;
    at.modified = io::file_time(std::chrono::seconds(200));
    auto x = d::attrs_of(at, &cur);
    EXPECT_EQ(x.flags, d::AttrAcModTime);
    EXPECT_EQ(x.atime, 100u);
    EXPECT_EQ(x.mtime, 200u);
}

TEST(SftpUnits, StatusesAndErrnos) {
    EXPECT_EQ(d::status_error(d::FxNoSuchFile), std::errc::no_such_file_or_directory);
    EXPECT_EQ(d::status_error(d::FxPermissionDenied), std::errc::permission_denied);
    EXPECT_EQ(d::status_error(d::FxOpUnsupported), std::errc::not_supported);
    EXPECT_EQ(d::status_error(d::FxFailure), net::errc::sftp_failure);
    EXPECT_EQ(d::status_error(d::FxBadMessage), net::errc::sftp_protocol);
    EXPECT_EQ(d::status_error(d::FxConnectionLost), io::errc::closed);
    EXPECT_EQ(d::status_error(99), net::errc::sftp_failure);
    EXPECT_EQ(d::status_of_errno(ENOENT), d::FxNoSuchFile);
    EXPECT_EQ(d::status_of_errno(EACCES), d::FxPermissionDenied);
    EXPECT_EQ(d::status_of_errno(EEXIST), d::FxFailure);
    EXPECT_EQ(d::status_of_errno(0), d::FxOk);
}

TEST(SftpUnits, TheResolverNeverLeavesTheRoot) {
    d::Tree fs(sftp_test::memory_tree());
    sftp_test::put(fs, "home/ann/file", "x");
    sftp_test::put(fs, "top", "t");
    ASSERT_EQ(fs.symlink("/home", "home/ann/abs"), 0);           // absolute: from the root
    ASSERT_EQ(fs.symlink("../../..", "home/ann/up"), 0);         // relative, past the root
    ASSERT_EQ(fs.symlink("loop2", "home/ann/loop1"), 0);
    ASSERT_EQ(fs.symlink("loop1", "home/ann/loop2"), 0);
    ASSERT_EQ(fs.symlink("/etc/passwd", "home/ann/passwd"), 0);  // dangling inside the root
    std::string rel;
    auto r = [&](std::string_view p, bool follow = true) {
        int e = d::resolve(fs, p, "/home/ann", follow, rel);
        return e ? "errno " + std::to_string(e) : "/" + rel;
    };
    EXPECT_EQ(r("/"), "/");
    EXPECT_EQ(r(""), "/home/ann");
    EXPECT_EQ(r("."), "/home/ann");
    EXPECT_EQ(r("file"), "/home/ann/file");
    EXPECT_EQ(r("../../../../../.."), "/");
    EXPECT_EQ(r("/../../top"), "/top");
    EXPECT_EQ(r("//home///ann/./file"), "/home/ann/file");
    EXPECT_EQ(r("abs/ann/file"), "/home/ann/file");
    EXPECT_EQ(r("up"), "/");
    EXPECT_EQ(r("up/top"), "/top");
    EXPECT_EQ(r("up/../../../top"), "/top");
    EXPECT_EQ(r("passwd"), "errno " + std::to_string(ENOENT));   // its target's directory not there under the root
    fs.mkdir("etc", 0755);
    EXPECT_EQ(r("passwd"), "/etc/passwd");                     // a name to make, under the root
    EXPECT_EQ(r("passwd", false), "/home/ann/passwd");
    EXPECT_EQ(r("loop1"), "errno " + std::to_string(ELOOP));
    EXPECT_EQ(r("loop1", false), "/home/ann/loop1");
    EXPECT_EQ(r("nothing/file"), "errno " + std::to_string(ENOENT));
    EXPECT_EQ(r("file/below"), "errno " + std::to_string(ENOTDIR));
    EXPECT_EQ(r(std::string_view("a\0b", 3)), "errno " + std::to_string(EINVAL));
    EXPECT_EQ(r(std::string(5000, 'a')), "errno " + std::to_string(EINVAL));
    // what any path resolves to is a path of plain names
    for (std::string_view p : {"..", "/..", "../x", "up/up/up", "abs/../..", "./../home/ann/up/home"}) {
        if (d::resolve(fs, p, "/home/ann", true, rel) == 0) {
            EXPECT_EQ(rel.find(".."), std::string::npos) << p;
            EXPECT_TRUE(rel.empty() || rel[0] != '/') << p;
        }
    }
}

TEST(SftpUnits, InitComesFirst) {
    d::ServerCore core(sftp_test::memory_tree(), {});
    d::Bytes p, out;
    d::Writer w(p);
    w.u8(d::FxpStat).u32(1).string("/");
    EXPECT_FALSE(core.handle(p.data(), p.size(), out));
    d::Bytes init;
    d::Writer iw(init);
    iw.u8(d::FxpInit).u32(3);
    EXPECT_TRUE(core.handle(init.data(), init.size(), out));
    d::Reader r(out.data() + 4, out.size() - 4);
    EXPECT_EQ(r.u8(), d::FxpVersion);
    EXPECT_EQ(r.u32(), 3u);
    int ext = 0;
    while (r.ok() && r.left()) {
        r.string();
        r.string();
        ++ext;
    }
    EXPECT_EQ(ext, int(std::size(d::extensions)));
    // an empty packet, a packet without its id
    d::Bytes none;
    EXPECT_FALSE(core.handle(none.data(), 0, out));
    uint8_t lone = d::FxpStat;
    EXPECT_FALSE(core.handle(&lone, 1, out));
}

TEST(SftpUnits, EveryRequestOverATreeInMemory) {
    Session s;
    // files: open, write, read, fstat, fsetstat, close
    auto h = s.handle("/f", d::FxfWrite | d::FxfCreat);
    ASSERT_EQ(h.size(), 4u);
    d::Bytes wr;
    d::Writer ww(wr);
    ww.string(h).u64(0).string("hello world");
    EXPECT_EQ(s.status(d::FxpWrite, wr), d::FxOk);
    EXPECT_EQ(s.status(d::FxpClose, Session::str(h)), d::FxOk);
    EXPECT_EQ(s.status(d::FxpClose, Session::str(h)), d::FxFailure);   // closed already
    h = s.handle("/f", d::FxfRead);
    d::Bytes rd;
    d::Writer rw(rd);
    rw.string(h).u64(6).u32(100);
    auto data = s.call(d::FxpRead, rd);
    ASSERT_EQ(data[0], d::FxpData);
    d::Reader dr(data.data() + 5, data.size() - 5);
    EXPECT_EQ(dr.string().view(), "world");
    d::Bytes past;
    d::Writer pw(past);
    pw.string(h).u64(11).u32(10);
    EXPECT_EQ(s.status(d::FxpRead, past), d::FxEof);
    auto st = s.call(d::FxpFstat, Session::str(h));
    ASSERT_EQ(st[0], d::FxpAttrs);
    // the write of a read handle's file: the tree refuses nothing here
    // (the handle was opened for reading; a disk refuses with EBADF)
    s.status(d::FxpClose, Session::str(h));
    // paths: stat, lstat, setstat, mkdir, opendir/readdir, rename, remove
    EXPECT_EQ(s.call(d::FxpStat, Session::str("/f"))[0], d::FxpAttrs);
    EXPECT_EQ(s.status(d::FxpStat, Session::str("/none")), d::FxNoSuchFile);
    d::Bytes ss;
    d::Writer sw(ss);
    sw.string("/f");
    d::Attrs size;
    size.flags = d::AttrSize;
    size.size = 3;
    d::write_attrs(sw, size);
    EXPECT_EQ(s.status(d::FxpSetstat, ss), d::FxOk);
    d::Bytes mk;
    d::Writer mw(mk);
    mw.string("/dir");
    d::write_attrs(mw, d::Attrs{});
    EXPECT_EQ(s.status(d::FxpMkdir, mk), d::FxOk);
    EXPECT_EQ(s.status(d::FxpMkdir, mk), d::FxFailure);   // there already
    auto dh = s.call(d::FxpOpendir, Session::str("/"));
    ASSERT_EQ(dh[0], d::FxpHandle);
    d::Reader hr(dh.data() + 5, dh.size() - 5);
    std::string dirh(hr.string().view());
    auto names = s.call(d::FxpReaddir, Session::str(dirh));
    ASSERT_EQ(names[0], d::FxpName);
    EXPECT_EQ(d::load32(names.data() + 5), 2u);   // dir, f
    EXPECT_EQ(s.status(d::FxpReaddir, Session::str(dirh)), d::FxEof);
    EXPECT_EQ(s.status(d::FxpClose, Session::str(dirh)), d::FxOk);
    EXPECT_EQ(s.status(d::FxpRename, Session::two("/f", "/dir/g")), d::FxOk);
    sftp_test::put(*s.fs, "other", "o");
    EXPECT_EQ(s.status(d::FxpRename, Session::two("/other", "/dir/g")), d::FxFailure);   // RENAME: no replacing
    d::Bytes pr;
    d::Writer prw(pr);
    prw.string("posix-rename@openssh.com").string("/other").string("/dir/g");
    EXPECT_EQ(s.status(d::FxpExtended, pr), d::FxOk);
    EXPECT_EQ(s.status(d::FxpRmdir, Session::str("/dir")), d::FxFailure);   // not empty
    EXPECT_EQ(s.status(d::FxpRemove, Session::str("/dir")), d::FxFailure);  // a directory
    EXPECT_EQ(s.status(d::FxpRemove, Session::str("/dir/g")), d::FxOk);
    EXPECT_EQ(s.status(d::FxpRmdir, Session::str("/dir")), d::FxOk);
    EXPECT_EQ(s.status(d::FxpRmdir, Session::str("/")), d::FxPermissionDenied);   // the root
    // symlinks in OpenSSH's order: target, link
    sftp_test::put(*s.fs, "t", "x");
    EXPECT_EQ(s.status(d::FxpSymlink, Session::two("../../t", "/l")), d::FxOk);
    EXPECT_EQ(s.name_of(d::FxpReadlink, "/l"), "../../t");
    EXPECT_EQ(s.name_of(d::FxpRealpath, "/l"), "/t");
    EXPECT_EQ(s.name_of(d::FxpRealpath, "/../.."), "/");
    // extensions
    d::Bytes lim;
    d::Writer lw(lim);
    lw.string("limits@openssh.com");
    EXPECT_EQ(s.call(d::FxpExtended, lim)[0], d::FxpExtendedReply);
    d::Bytes vfs;
    d::Writer vw(vfs);
    vw.string("statvfs@openssh.com").string("/");
    EXPECT_EQ(s.call(d::FxpExtended, vfs)[0], d::FxpExtendedReply);
    d::Bytes hl;
    d::Writer hw(hl);
    hw.string("hardlink@openssh.com").string("/t").string("/t2");
    EXPECT_EQ(s.status(d::FxpExtended, hl), d::FxOk);
    d::Bytes ex;
    d::Writer exw(ex);
    exw.string("expand-path@openssh.com").string("~/t");
    EXPECT_EQ(s.call(d::FxpExtended, ex)[0], d::FxpName);
    d::Bytes other;
    d::Writer ow(other);
    ow.string("expand-path@openssh.com").string("~root/x");
    EXPECT_EQ(s.status(d::FxpExtended, other), d::FxFailure);
    d::Bytes unk;
    d::Writer uw(unk);
    uw.string("copy-data");
    EXPECT_EQ(s.status(d::FxpExtended, unk), d::FxOpUnsupported);
    EXPECT_EQ(s.status(77, d::Bytes()), d::FxOpUnsupported);
    // malformed fields: a bad message, the session goes on
    d::Bytes cut = {0, 0, 0, 9, 'x'};
    EXPECT_EQ(s.status(d::FxpOpen, cut), d::FxBadMessage);
    EXPECT_EQ(s.call(d::FxpStat, Session::str("/t"))[0], d::FxpAttrs);
}

TEST(SftpUnits, TheHandlesLimitAndReadOnly) {
    net::sftp::server_options o;
    o.max_handles = 3;
    Session s(o);
    sftp_test::put(*s.fs, "f", "x");
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(s.handle("/f", d::FxfRead).size(), 4u);
    }
    EXPECT_EQ(s.handle("/f", d::FxfRead), "");
    EXPECT_EQ(s.core->open_handles(), 3u);
    net::sftp::server_options ro;
    ro.read_only = true;
    Session r(ro);
    sftp_test::put(*r.fs, "f", "x");
    EXPECT_EQ(r.handle("/f", d::FxfRead).size(), 4u);
    EXPECT_EQ(r.handle("/f", d::FxfWrite), "");
    EXPECT_EQ(r.status(d::FxpRemove, Session::str("/f")), d::FxPermissionDenied);
    EXPECT_EQ(r.status(d::FxpRename, Session::two("/f", "/g")), d::FxPermissionDenied);
    EXPECT_EQ(r.status(d::FxpSymlink, Session::two("/f", "/g")), d::FxPermissionDenied);
    d::Bytes mk;
    d::Writer mw(mk);
    mw.string("/dir");
    d::write_attrs(mw, d::Attrs{});
    EXPECT_EQ(r.status(d::FxpMkdir, mk), d::FxPermissionDenied);
    EXPECT_EQ(r.call(d::FxpStat, Session::str("/f"))[0], d::FxpAttrs);
}

// A directory of a resolved path swapped for a symlink to the outside
// before the operation (another session's rename, another process): every
// call of the disk's tree refuses to follow it
TEST(SftpUnits, TheDiskNeverFollowsASymlinkComeMeanwhile) {
    namespace fsys = std::filesystem;
    const fsys::path base = sgcl_test::temp_root() / ("sgcl_sftp_swap_" + std::to_string(::getpid()));
    fsys::remove_all(base);
    fsys::create_directories(base / "root" / "d");
    fsys::create_directories(base / "outside");
    std::ofstream(base / "root" / "d" / "x") << "inside";
    std::ofstream(base / "outside" / "x") << "secret";
    sftp_test::DiskTree disk((base / "root").string());
    d::Tree fs(disk.fs);
    int h = 0;
    ASSERT_EQ(fs.open("d/x", d::FxfRead, 0, h), 0);
    fs.close(h);
    fsys::remove_all(base / "root" / "d");
    fsys::create_directory_symlink(base / "outside", base / "root" / "d");
    d::Attrs a;
    EXPECT_NE(fs.open("d/x", d::FxfRead, 0, h), 0);
    EXPECT_NE(fs.open("d/y", d::FxfWrite | d::FxfCreat, 0644, h), 0);
    EXPECT_NE(fs.lstat("d/x", a), 0);
    std::string text;
    EXPECT_NE(fs.readlink("d/x", text), 0);
    std::vector<d::DirEntry> list;
    EXPECT_NE(fs.list("d", list), 0);
    a.flags = d::AttrPermissions | d::AttrSize;
    a.permissions = 0777;
    a.size = 0;
    EXPECT_NE(fs.setstat("d/x", a, true), 0);
    EXPECT_NE(fs.remove("d/x"), 0);
    EXPECT_NE(fs.mkdir("d/new", 0755), 0);
    EXPECT_NE(fs.rmdir("d/new"), 0);
    EXPECT_NE(fs.rename("d/x", "taken", true), 0);
    EXPECT_NE(fs.symlink("/", "d/l"), 0);
    EXPECT_NE(fs.link("d/x", "h"), 0);
    net::sftp::file_system_info v;
    EXPECT_NE(fs.statvfs("d/x", v), 0);
    // the outside untouched, nothing made there
    EXPECT_EQ(fsys::file_size(base / "outside" / "x"), 6u);
    EXPECT_EQ(fsys::status(base / "outside" / "x").permissions() & fsys::perms::others_write, fsys::perms::none);
    EXPECT_FALSE(fsys::exists(base / "outside" / "y"));
    EXPECT_FALSE(fsys::exists(base / "outside" / "new"));
    EXPECT_FALSE(fsys::exists(base / "outside" / "l"));
    EXPECT_FALSE(fsys::exists(base / "root" / "taken"));
    EXPECT_FALSE(fsys::exists(base / "root" / "h"));
    // the root itself, and a root that is not there
    EXPECT_EQ(fs.lstat("", a), 0);
    EXPECT_EQ(fs.list("", list), 0);
    EXPECT_EQ(io::dir_fs(sgcl::string((base / "none").string())).error().code(), std::errc::no_such_file_or_directory);
    fsys::remove_all(base);
}

// server_options::authorize (DESIGN 625; DESIGN 534 suppl. 1 pt 2): each
// request's name after resolution, with its operation and the session's
// user (never mapped); deny answers SSH_FX_PERMISSION_DENIED with the
// reason, replace resolves the new name within the tree, never asks the
// hook again; the names a client is told (REALPATH) are not asked. A hook
// that throws, both kinds, fails that request SSH_FX_FAILURE "internal
// error", nothing of the exception sent, and tells on_error once; the
// session goes on (DESIGN 1244; before, PERMISSION_DENIED with what())
TEST(SftpUnits, Authorize) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    std::vector<std::tuple<std::string, io::fs_op, std::string>> seen;   // plain strings: a std container
    net::sftp::server_options o;
    hook_throw::tell_into(o, log);
    o.authorize = [&seen](const net::sftp::access& a) {
        seen.emplace_back(a.user.str(), a.op, a.name.str());
        const std::string_view n = a.name.as_string_view();
        if (n == "boom") {
            hook_throw::raise(hook_throw::kind::standard);
        }
        if (n == "boom1") {
            hook_throw::raise(hook_throw::kind::other);
        }
        if (n.starts_with("ro")) {
            return a.op == io::fs_op::stat || a.op == io::fs_op::read || a.op == io::fs_op::read_dir ? decision<string>::allow()
                                                                                                   : decision<string>::deny(string("read-only area"));
        }
        if (n == "escape") {
            return decision<string>::replace(string("../../../top"));   // no valid name: refused
        }
        if (n.starts_with("home/") || n == "home" || n == "top") {
            return decision<string>::allow();
        }
        return decision<string>::replace(n == "." ? string("home/ann") : string("home/ann/" + a.name.str()));
    };
    Session s(o, sgcl::string("ann"));
    sftp_test::put(*s.fs, "ro/doc", "read me");
    sftp_test::put(*s.fs, "top", "t");
    ASSERT_EQ(s.fs->mkdir("home", 0755), 0);
    ASSERT_EQ(s.fs->mkdir("home/ann", 0755), 0);
    // replace: a per-user home, the hook asked once a name
    seen.clear();
    EXPECT_EQ(s.handle("/x", d::FxfWrite | d::FxfCreat).size(), 4u);
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(std::get<0>(seen[0]), "ann");               // the session's user as it is
    EXPECT_EQ(std::get<1>(seen[0]), io::fs_op::create);
    EXPECT_EQ(std::get<2>(seen[0]), "x");                 // the resolved name, as a valid name
    d::Attrs a;
    EXPECT_EQ(s.fs->lstat("home/ann/x", a), 0);
    EXPECT_NE(s.fs->lstat("x", a), 0);
    // deny with its reason, per operation
    EXPECT_EQ(s.call(d::FxpStat, Session::str("/ro/doc"))[0], d::FxpAttrs);
    EXPECT_EQ(s.status_text(d::FxpRemove, Session::str("/ro/doc")), std::to_string(d::FxPermissionDenied) + " read-only area");
    EXPECT_EQ(s.handle("/ro/doc", d::FxfWrite), "");
    EXPECT_EQ(s.handle("/ro/doc", d::FxfRead).size(), 4u);
    d::Bytes mk;
    d::Writer mw(mk);
    mw.string("/ro/new");
    d::write_attrs(mw, d::Attrs{});
    EXPECT_EQ(s.status(d::FxpMkdir, mk), d::FxPermissionDenied);
    EXPECT_EQ(s.status(d::FxpRename, Session::two("/top", "/ro/top")), d::FxPermissionDenied);
    EXPECT_EQ(s.status(d::FxpSymlink, Session::two("/top", "/ro/l")), d::FxPermissionDenied);
    // a hook that throws fails that request, with a fixed text, and tells on_error
    EXPECT_EQ(s.status_text(d::FxpStat, Session::str("/boom")), std::to_string(d::FxFailure) + " internal error");
    EXPECT_EQ(s.status_text(d::FxpStat, Session::str("/boom1")), std::to_string(d::FxFailure) + " internal error");
    ASSERT_EQ(log->size(), 2u);
    for (size_t i = 0; i < 2; ++i) {
        EXPECT_TRUE(hook_throw::told(log->at(i), hook_throw::kinds[i])) << log->at(i);
        EXPECT_EQ(log->at(i).find("authorize, for ann threw"), 0u) << log->at(i);
    }
    // a replacement that is no valid name (one that would leave the tree) is refused
    seen.clear();
    EXPECT_EQ(s.status(d::FxpStat, Session::str("/escape")), d::FxPermissionDenied);
    EXPECT_EQ(seen.size(), 1u);                                            // never asked again
    // REALPATH answers the client's view, asked as a stat; a deny answers the text
    seen.clear();
    EXPECT_EQ(s.name_of(d::FxpRealpath, "/x/../x"), "/x");
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(std::get<1>(seen[0]), io::fs_op::stat);
    EXPECT_EQ(s.name_of(d::FxpRealpath, "/boom/../boom"), "status " + std::to_string(d::FxFailure));   // a throw: no name told
    EXPECT_EQ(log->size(), 3u);
    // the operations named: rename's two, opendir, readlink, setstat
    seen.clear();
    (void)s.status(d::FxpRename, Session::two("/x", "/y"));
    ASSERT_EQ(seen.size(), 2u);
    EXPECT_EQ(std::get<1>(seen[0]), io::fs_op::rename_from);
    EXPECT_EQ(std::get<1>(seen[1]), io::fs_op::rename_to);
    EXPECT_EQ(s.fs->lstat("home/ann/y", a), 0);
    seen.clear();
    (void)s.call(d::FxpOpendir, Session::str("/"));
    EXPECT_EQ(std::get<1>(seen.back()), io::fs_op::read_dir);
    EXPECT_EQ(std::get<2>(seen.back()), ".");
    // no hook: every request as before
    Session plain;
    sftp_test::put(*plain.fs, "f", "x");
    EXPECT_EQ(plain.call(d::FxpStat, Session::str("/f"))[0], d::FxpAttrs);
    EXPECT_EQ(log->size(), 3u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}

// authorize's replace as a per-user mapping (review c1-g1 C1): the name is
// mapped first and walked below the root it maps to, so a user's own link
// stays in her area (an absolute target from her root, ".." stopping there)
// and a nested path of her area works. Before: the replacement was
// resolved again from the tree's root with links followed (ann read bob's
// secret through her link "/evil" -> "/home/bob/secret"), and the client's
// path was resolved in the whole tree before the hook (OPEN "/docs/a" of
// her "docs" was ENOENT)
TEST(SftpUnits, AuthorizeReplaceKeepsAUsersLinksInHerArea) {
    for (int disk = 0; disk < 2; ++disk) {
        sgcl_test::TempDir dir("sgcl-sftp-users");
        io::fs tree = disk ? io::dir_fs(sgcl::string(dir.path().string())).value() : sftp_test::memory_tree();
        sftp_test::ClosedAtEnd closed{tree};   // after the sessions over it end
        ASSERT_TRUE(sftp_test::put(tree, "home/bob/secret", "bob's secret"));
        ASSERT_TRUE(tree.mkdir("home/ann"));
        net::sftp::server_options o;
        o.authorize = [](const net::sftp::access& a) {
            return decision<string>::replace(io::path::join({string("home"), a.user, a.name}));
        };
        Session s(o, sgcl::string("ann"), tree);
        // her links out: an absolute target, one up past her root
        EXPECT_EQ(s.status(d::FxpSymlink, Session::two("/home/bob/secret", "/evil")), d::FxOk) << disk;
        EXPECT_EQ(s.status(d::FxpSymlink, Session::two("../bob/secret", "/up")), d::FxOk);
        EXPECT_EQ(std::string(tree.read_link("home/ann/evil").value().as_string_view()), "/home/bob/secret");   // stored as given
        for (const char* p : {"/evil", "/up"}) {
            const std::string h = s.handle(p, d::FxfRead);
            if (!h.empty()) {
                EXPECT_NE(s.read(h, 0, 64), "bob's secret") << p;
            }
            EXPECT_EQ(h, "") << p;   // home/ann/home/bob/secret, home/ann/bob/secret: not there
            EXPECT_EQ(s.status(d::FxpStat, Session::str(p)), d::FxNoSuchFile) << p;
        }
        // a nested path of her area
        d::Bytes mk;
        d::Writer mw(mk);
        mw.string("/docs");
        d::write_attrs(mw, d::Attrs{});
        EXPECT_EQ(s.status(d::FxpMkdir, mk), d::FxOk);
        const std::string h = s.handle("/docs/a", d::FxfWrite | d::FxfCreat);
        ASSERT_NE(h, "") << disk;
        EXPECT_EQ(s.write(h, 0, "mine"), d::FxOk);
        EXPECT_EQ(std::string(tree.read_text("home/ann/docs/a").value().as_string_view()), "mine");
        // her own link inside her area is followed there
        EXPECT_EQ(s.status(d::FxpSymlink, Session::two("/docs/a", "/alias")), d::FxOk);
        const std::string ha = s.handle("/alias", d::FxfRead);
        ASSERT_NE(ha, "");
        EXPECT_EQ(s.read(ha, 0, 64), "mine");
        EXPECT_EQ(s.name_of(d::FxpRealpath, "/docs/../alias"), "/docs/a");
        EXPECT_EQ(s.name_of(d::FxpRealpath, "/docs/sub"), "/docs/sub");   // a name to make
        // bob's file by its own name is hers: not there
        EXPECT_EQ(s.status(d::FxpStat, Session::str("/home/bob/secret")), d::FxNoSuchFile);
    }
}

// A link that leads out of the area its name was mapped to: asked again for
// the name it leads to, refused when that maps under another root
TEST(SftpUnits, AuthorizeAskedAgainWhereALinkLeads) {
    io::fs tree = sftp_test::memory_tree();
    ASSERT_TRUE(sftp_test::put(tree, "shared/doc", "shared"));
    ASSERT_TRUE(sftp_test::put(tree, "private/x", "private"));
    ASSERT_TRUE(tree.symlink("/private/x", "shared/to_private"));   // the administrator's link in the shared area
    ASSERT_TRUE(tree.symlink("/shared/doc", "shared/to_doc"));
    ASSERT_TRUE(tree.mkdir("home/ann") || tree.mkdir_all("home/ann"));
    std::vector<std::string> seen;
    net::sftp::server_options o;
    o.authorize = [&seen](const net::sftp::access& a) {
        seen.push_back(a.name.str());
        if (a.name.as_string_view().starts_with("shared/") || a.name.as_string_view() == "shared") {
            return decision<string>::allow();
        }
        if (a.name.as_string_view().starts_with("private")) {
            return decision<string>::deny(string("private"));
        }
        return decision<string>::replace(io::path::join({string("home"), a.user, a.name}));
    };
    Session s(o, sgcl::string("ann"), tree);
    EXPECT_EQ(s.status_text(d::FxpStat, Session::str("/shared/to_private")), std::to_string(d::FxPermissionDenied) + " private");
    EXPECT_EQ(seen, (std::vector<std::string>{"shared/to_private", "private/x"}));
    EXPECT_EQ(s.call(d::FxpStat, Session::str("/shared/to_doc"))[0], d::FxpAttrs);   // allowed both times
    // a link of the allowed area to a name the hook maps elsewhere: refused
    ASSERT_TRUE(tree.symlink("/mine", "shared/to_home"));
    ASSERT_TRUE(sftp_test::put(tree, "mine", "the tree's"));
    EXPECT_EQ(s.status(d::FxpStat, Session::str("/shared/to_home")), d::FxPermissionDenied);
}

// A served memory_fs() has limits by default (review c1-g1 C4: a SETSTAT
// size of 2^44 or a 1-byte WRITE at 2^44 ended the process: the managed
// heap refused the allocation): the request fails, the tree unchanged
TEST(SftpUnits, ADefaultMemoryTreeRefusesAHugeSize) {
    io::fs tree = io::memory_fs();
    Session s({}, {}, tree);
    const std::string h = s.handle("/f", d::FxfWrite | d::FxfCreat);
    ASSERT_NE(h, "");
    EXPECT_NE(s.write(h, uint64_t(1) << 44, "x"), d::FxOk);
    EXPECT_NE(s.set_size("/f", uint64_t(1) << 44), d::FxOk);
    EXPECT_EQ(tree.stat("f").value().size, 0u);
    EXPECT_EQ(s.write(h, 3, "x"), d::FxOk);
    EXPECT_EQ(tree.stat("f").value().size, 4u);
}

// A served memory_fs() ends a flood of links in ENOSPC, never the process
// (review c1-g1 R1: a link's target and a name, up to 4 KB each, were
// counted nowhere: ~25 000 SYMLINKs of 4000-byte targets, ~100 MB, ended
// it at a 128 MiB heap). The reviewer's flood, then the longest a request
// may give (255-byte names, FsMaxResolved-byte targets) until refused:
// each answered, the targets counted with the files' bytes and the entries
// by max_nodes, which the default limits keep within the heap
TEST(SftpUnits, ASymlinkFloodEndsInENOSPCNotTheProcess) {
    const size_t limit_before = collector::get_memory_limit();
    collector::set_memory_limit(collector::get_committed_memory() + (size_t(128) << 20));
    {
        io::fs tree = io::memory_fs();
        Session s({}, {}, tree);
        const std::string target(4000, 't');   // past FsMaxResolved on macOS: refused at once
        size_t made = 0;
        while (made < 40000 && s.status(d::FxpSymlink, Session::two(target, "/l" + std::to_string(made))) == d::FxOk) {
            ++made;
        }
        EXPECT_LT(made, 40000u);
        const std::string longest(io::detail::FsMaxResolved, 'u');
        std::string name = "/" + std::string(255, 'n');
        size_t more = 0;
        for (; more < 1000000; ++more) {
            for (size_t k = 0, v = more; k < 8; ++k, v /= 10) {
                name[1 + k] = char('0' + v % 10);
            }
            const uint32_t st = s.status(d::FxpSymlink, Session::two(longest, name));
            if (st != d::FxOk) {
                EXPECT_EQ(st, d::FxFailure);   // ENOSPC
                break;
            }
        }
        EXPECT_LT(more, 1000000u);
        EXPECT_GT(more, 1000u);
        auto space = tree.space(".");
        ASSERT_TRUE(space);
        EXPECT_LE(space->used, space->total);
    }
    collector::set_memory_limit(limit_before);
}

// The server's calls on the tree follow no link (a strict view, review
// c1-g1 C2): a link swapped in on a resolved name's way inside the root
// (another session's SYMLINK and RENAME, a local process) is refused, on
// the disk and in memory
TEST(SftpUnits, TheTreesCallsNeverFollowALinkInside) {
    for (int disk = 0; disk < 2; ++disk) {
        sgcl_test::TempDir dir("sgcl-sftp-inside");
        io::fs tree = disk ? io::dir_fs(sgcl::string(dir.path().string())).value() : sftp_test::memory_tree();
        sftp_test::ClosedAtEnd closed{tree};   // after the sessions over it end
        ASSERT_TRUE(sftp_test::put(tree, "home/ann/a/secret", "ann's"));
        ASSERT_TRUE(sftp_test::put(tree, "home/bob/secret", "bob's secret"));
        d::Tree t(tree);
        std::string rel;
        ASSERT_EQ(d::resolve(t, "/home/ann/a/secret", "/", true, rel), 0);
        EXPECT_EQ(rel, "home/ann/a/secret");
        // a swapped for a link to bob's directory
        ASSERT_TRUE(tree.remove("home/ann/a/secret"));
        ASSERT_TRUE(tree.remove("home/ann/a"));
        ASSERT_TRUE(tree.symlink("../bob", "home/ann/a"));
        int h = 0;
        EXPECT_NE(t.open(rel, d::FxfRead, 0, h), 0) << disk;
        d::Attrs a;
        EXPECT_NE(t.lstat(rel, a), 0);
        std::vector<d::DirEntry> list;
        EXPECT_NE(t.list("home/ann/a", list), 0);
        a.flags = d::AttrSize;
        a.size = 0;
        EXPECT_NE(t.setstat(rel, a, true), 0);
        EXPECT_NE(t.remove(rel), 0);
        EXPECT_NE(t.rename(rel, "taken", true), 0);
        EXPECT_EQ(std::string(tree.read_text("home/bob/secret").value().as_string_view()), "bob's secret");
        // the walk of a path follows it, within the tree
        ASSERT_EQ(d::resolve(t, "/home/ann/a/secret", "/", true, rel), 0);
        EXPECT_EQ(rel, "home/bob/secret");
    }
}

// The listing budget of a session's open directory handles (module review
// D1, DESIGN 1007): a handle keeps the names alone, counted as allocated
// against server_options::max_listing_bytes; READDIR stats a batch
namespace {
    // A directory "d" of n empty files f0000 .. in a session's tree
    void fill_directory(Session& s, size_t n) {
        char name[32];
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(name, sizeof name, "d/f%04zu", i);
            ASSERT_TRUE(sftp_test::put(*s.fs, name, ""));
        }
    }

    // OPENDIR's handle, or "" with the status's text in `why`
    std::string opendir(Session& s, std::string_view path, std::string* why = nullptr) {
        auto r = s.call(d::FxpOpendir, Session::str(path));
        if (r[0] != d::FxpHandle) {
            if (why) {
                d::Reader rd(r.data() + 5, r.size() - 5);
                const uint32_t c = rd.u32();
                *why = std::to_string(c) + " " + std::string(rd.string().view());
            }
            return "";
        }
        d::Reader rd(r.data() + 5, r.size() - 5);
        return std::string(rd.string().view());
    }

    // One READDIR's entries (names with attributes), empty at FxEof
    std::vector<d::DirEntry> readdir(Session& s, const std::string& h, uint32_t* status = nullptr) {
        auto r = s.call(d::FxpReaddir, Session::str(h));
        std::vector<d::DirEntry> got;
        if (r[0] != d::FxpName) {
            if (status) {
                *status = d::load32(r.data() + 5);
            }
            return got;
        }
        d::Reader rd(r.data() + 5, r.size() - 5);
        const uint32_t count = rd.u32();
        for (uint32_t i = 0; i < count; ++i) {
            d::DirEntry e;
            e.name = std::string(rd.string().view());
            (void)rd.string();   // the long name
            EXPECT_TRUE(d::read_attrs(rd, e.attrs));
            got.push_back(e);
        }
        EXPECT_TRUE(rd.ok());
        return got;
    }
}

// What one listing of 10 names costs (their bytes and separators as the
// string allocated them) is the budget: one OPENDIR fits, a second is
// refused with the budget named; a byte less and none fits
TEST(SftpUnits, TheListingBudgetAtItsLimitAndOneBytePast) {
    size_t cost = 0;
    {
        Session s;
        fill_directory(s, 10);
        ASSERT_NE(opendir(s, "/d"), "");
        cost = s.core->listing_bytes();
        EXPECT_GE(cost, 10u * 6);   // "f0000" and its NUL, ten times
    }
    net::sftp::server_options o;
    o.max_listing_bytes = cost;
    Session at(o);
    fill_directory(at, 10);
    EXPECT_NE(opendir(at, "/d"), "");
    EXPECT_EQ(at.core->listing_bytes(), cost);
    std::string why;
    EXPECT_EQ(opendir(at, "/d", &why), "");
    EXPECT_EQ(why, std::to_string(d::FxFailure) + " the session's listing budget (" + std::to_string(cost) + " bytes) is spent: " +
                       std::to_string(cost) + " held, " + std::to_string(cost) + " more asked");
    EXPECT_EQ(at.core->open_handles(), 1u);
    o.max_listing_bytes = cost - 1;
    Session past(o);
    fill_directory(past, 10);
    EXPECT_EQ(opendir(past, "/d", &why), "");
    EXPECT_EQ(past.core->open_handles(), 0u);
    EXPECT_EQ(past.core->listing_bytes(), 0u);
    // an empty directory costs nothing: it opens past a spent budget
    ASSERT_TRUE(past.fs->fs().mkdir_all("empty"));
    const std::string e = opendir(past, "/empty");
    ASSERT_NE(e, "");
    uint32_t st = 0;
    EXPECT_TRUE(readdir(past, e, &st).empty());
    EXPECT_EQ(st, d::FxEof);
}

// CLOSE gives the names' bytes back: a second round of OPENDIRs succeeds
TEST(SftpUnits, CloseGivesTheListingsBytesBack) {
    size_t cost = 0;
    {
        Session s;
        fill_directory(s, 40);
        ASSERT_NE(opendir(s, "/d"), "");
        cost = s.core->listing_bytes();
    }
    net::sftp::server_options o;
    o.max_listing_bytes = 3 * cost;
    Session s(o);
    fill_directory(s, 40);
    for (int round = 0; round < 3; ++round) {
        std::string h[3];
        for (auto& x : h) {
            x = opendir(s, "/d");
            ASSERT_NE(x, "") << "round " << round;
        }
        EXPECT_EQ(opendir(s, "/d"), "");
        EXPECT_EQ(s.core->listing_bytes(), 3 * cost);
        (void)readdir(s, h[0]);   // a handle read part of the way gives back the same
        for (auto& x : h) {
            EXPECT_EQ(s.status(d::FxpClose, Session::str(x)), d::FxOk);
        }
        EXPECT_EQ(s.core->listing_bytes(), 0u);
        EXPECT_EQ(s.core->open_handles(), 0u);
    }
}

// READDIR's batches give what the old listing gave, in its order and with
// its attributes (Tree::list, the whole listing stat'ed at once, which the
// old OPENDIR kept): files of different sizes, a directory, a symlink
TEST(SftpUnits, ReaddirAnswersAsTheWholeListingDid) {
    Session s;
    fill_directory(s, 250);
    ASSERT_TRUE(sftp_test::put(*s.fs, "d/sized", "twelve bytes"));
    ASSERT_TRUE(s.fs->fs().mkdir_all("d/sub"));
    EXPECT_EQ(s.status(d::FxpSymlink, Session::two("f0001", "/d/link")), d::FxOk);
    std::vector<d::DirEntry> old;
    ASSERT_EQ(s.fs->list("d", old), 0);
    ASSERT_EQ(old.size(), 253u);
    const std::string h = opendir(s, "/d");
    ASSERT_NE(h, "");
    std::vector<d::DirEntry> got;
    size_t batches = 0;
    for (;;) {
        uint32_t st = 0;
        auto b = readdir(s, h, &st);
        if (b.empty()) {
            EXPECT_EQ(st, d::FxEof);
            break;
        }
        EXPECT_LE(b.size(), 100u);
        got.insert(got.end(), b.begin(), b.end());
        ++batches;
    }
    EXPECT_EQ(batches, 3u);
    ASSERT_EQ(got.size(), old.size());
    for (size_t i = 0; i < got.size(); ++i) {
        EXPECT_EQ(got[i].name, old[i].name) << i;
        EXPECT_EQ(got[i].attrs.flags, old[i].attrs.flags) << old[i].name;
        EXPECT_EQ(got[i].attrs.size, old[i].attrs.size) << old[i].name;
        EXPECT_EQ(got[i].attrs.permissions, old[i].attrs.permissions) << old[i].name;
        EXPECT_EQ(got[i].attrs.mtime, old[i].attrs.mtime) << old[i].name;
        EXPECT_EQ(got[i].attrs.atime, old[i].attrs.atime) << old[i].name;
    }
    EXPECT_EQ(s.status(d::FxpClose, Session::str(h)), d::FxOk);
}

// OPENDIR stats nothing; each READDIR stats its batch (100 names), not the
// directory's 1000
TEST(SftpUnits, ReaddirStatsABatchNotTheDirectory) {
    Session s;
    fill_directory(s, 1000);
    const uint64_t before = s.fs->lstats();
    const std::string h = opendir(s, "/d");
    ASSERT_NE(h, "");
    EXPECT_EQ(s.fs->lstats() - before, 0u);
    EXPECT_EQ(readdir(s, h).size(), 100u);
    EXPECT_EQ(s.fs->lstats() - before, 100u);
    EXPECT_EQ(readdir(s, h).size(), 100u);
    EXPECT_EQ(s.fs->lstats() - before, 200u);
}

// An entry removed after OPENDIR is left out of its batch, as a directory
// read at that time would not show it; the batch is still filled
TEST(SftpUnits, AnEntryGoneSinceOpendirIsLeftOut) {
    Session s;
    fill_directory(s, 150);
    const std::string h = opendir(s, "/d");
    ASSERT_NE(h, "");
    ASSERT_TRUE(s.fs->fs().remove("d/f0005"));
    ASSERT_TRUE(s.fs->fs().remove("d/f0120"));
    auto first = readdir(s, h);
    ASSERT_EQ(first.size(), 100u);
    EXPECT_EQ(first[4].name, "f0004");
    EXPECT_EQ(first[5].name, "f0006");
    EXPECT_EQ(first[99].name, "f0100");
    auto second = readdir(s, h);
    EXPECT_EQ(second.size(), 48u);
    for (const auto& e : second) {
        EXPECT_NE(e.name, "f0120");
    }
    uint32_t st = 0;
    EXPECT_TRUE(readdir(s, h, &st).empty());
    EXPECT_EQ(st, d::FxEof);
    // every name gone: FxEof at once
    Session g;
    fill_directory(g, 3);
    const std::string gh = opendir(g, "/d");
    for (const char* n : {"d/f0000", "d/f0001", "d/f0002"}) {
        ASSERT_TRUE(g.fs->fs().remove(n));
    }
    EXPECT_TRUE(readdir(g, gh, &st).empty());
    EXPECT_EQ(st, d::FxEof);
}

// A symlink's target over 4096 bytes is refused as too long, not as one
// holding a NUL (module review D5)
TEST(SftpUnits, ASymlinkTargetTooLongIsNamedSo) {
    Session s;
    const std::string target(4097, 'a');
    EXPECT_EQ(s.status_text(d::FxpSymlink, Session::two(target, "/l")), std::to_string(d::FxFailure) + " a target longer than 4096 bytes");
    std::string nul = "a";
    nul.push_back('\0');
    EXPECT_EQ(s.status_text(d::FxpSymlink, Session::two(nul, "/l")), std::to_string(d::FxFailure) + " a target with a NUL");
    // 4096 bytes, at the limit: past the server's check, the tree's to
    // answer (the memory tree's own limit on a path refuses it)
    EXPECT_NE(s.status_text(d::FxpSymlink, Session::two(std::string(4096, 'a'), "/l")), std::to_string(d::FxFailure) + " a target longer than 4096 bytes");
    EXPECT_EQ(s.status(d::FxpSymlink, Session::two("a", "/l")), d::FxOk);
}
