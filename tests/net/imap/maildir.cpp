//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::imap::maildir_backend on disk: the layout (cur/new/tmp, flags in
// names, sgcl-uidlist, sgcl-keywords, Maildir++ folders with modified
// UTF-7 and "." escaped), what other programs do to the files (a delivery
// into new/ with LF line ends, a flag renamed, a file removed) taken in
// with new UIDs and mod-sequences, a broken uidlist rebuilt, two handles
// on one directory (two processes) agreeing on UIDs, keywords past 26,
// renaming INBOX, quota, subscriptions kept; a server over it whose idle
// client hears a delivery made by another program; the parsers of names
// and lists (detail/maildir_names.h).
#include <tests/net/imap/helpers.h>
#include <src/net/imap/detail/maildir_names.h>
#include <tests/common/deep_tree.h>
#include <tests/common/small_stack.h>
#include <sgcl/core/atomic.h>

#include <concepts>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace sgcl_test::imap;
namespace imap = sgcl::net::imap;
namespace d = sgcl::net::imap::detail;
namespace fs = std::filesystem;

namespace {
    struct Dir {
        std::string path;

        explicit Dir(const std::string& name)
        : path(scratch_dir(name)) {
        }

        ~Dir() {
            fs::remove_all(path);
        }
    };

    std::vector<std::string> files(const std::string& dir) {
        std::vector<std::string> out;
        if (fs::exists(dir)) {
            for (const auto& e : fs::directory_iterator(dir)) {
                out.push_back(e.path().filename().string());
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    void write(const std::string& path, const std::string& data) {
        std::ofstream f(path, std::ios::binary);
        f << data;
    }

    bool has_flag(const imap::stored_message& m, const char* f) {
        for (const auto& x : m.flags) {
            if (x == f) {
                return true;
            }
        }
        return false;
    }
}

TEST(ImapMaildir, Layout) {
    Dir dir("layout");
    imap::maildir_backend md{sgcl::string(dir.path)};
    ASSERT_TRUE(md.add_user("alice", "pw"));
    EXPECT_TRUE(fs::is_directory(dir.path + "/alice/cur"));
    EXPECT_TRUE(fs::is_directory(dir.path + "/alice/new"));
    EXPECT_TRUE(fs::is_directory(dir.path + "/alice/tmp"));
    EXPECT_TRUE(md.authenticate("alice", "pw"));
    EXPECT_FALSE(md.authenticate("alice", "x"));
    auto r = md.append("alice", "INBOX", message("one"), {sgcl::string("\\Seen"), sgcl::string("\\Flagged")});
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->uid, 1u);
    auto cur = files(dir.path + "/alice/cur");
    ASSERT_EQ(cur.size(), 1u);
    EXPECT_TRUE(contains(cur[0], ":2,FS")) << cur[0];
    EXPECT_TRUE(contains(cur[0], ",S=" + std::to_string(msg_text("one").size()))) << cur[0];
    EXPECT_TRUE(files(dir.path + "/alice/tmp").empty());
    std::string list = slurp(dir.path + "/alice/sgcl-uidlist");
    EXPECT_EQ(list.rfind("SGCL1 ", 0), 0u) << list;
    EXPECT_TRUE(contains(list, "\n1 ")) << list;
    auto c = md.open("alice", "INBOX");
    ASSERT_TRUE(c);
    ASSERT_EQ(c->messages.size(), 1u);
    EXPECT_TRUE(has_flag(c->messages[0], "\\Seen"));
    auto text_back = md.read("alice", "INBOX", 1);
    ASSERT_TRUE(text_back);
    EXPECT_EQ(text(*text_back), msg_text("one"));
    EXPECT_FALSE(md.add_user("../evil", "x"));
    EXPECT_FALSE(md.add_user(".hidden", "x"));
    EXPECT_FALSE(md.add_user("a/b", "x"));
}

// A Maildir store is a handle (RULES 4 "Shape of types"): == by its state,
// its word in the atomics (core/detail/handle_word.h). Two handles made on
// one directory are two stores (two processes' view), not equal
static_assert(std::equality_comparable<imap::maildir_backend>);

TEST(ImapMaildir, AHandleEqualsByStoreAndIsAtomic) {
    Dir dir("handle");
    imap::maildir_backend a{sgcl::string(dir.path)};
    imap::maildir_backend b{sgcl::string(dir.path)};
    const imap::maildir_backend copy = a;
    EXPECT_TRUE(copy == a);
    EXPECT_FALSE(a == b);
    ASSERT_TRUE(copy.add_user("alice", "pw"));
    sgcl::atomic<imap::maildir_backend> current(b);   // no empty Maildir store: made with one
    current.store(a);
    imap::maildir_backend expected = b;
    EXPECT_FALSE(current.compare_exchange_strong(expected, b));
    EXPECT_TRUE(expected == a);
    EXPECT_TRUE(current.load().authenticate("alice", "pw"));
    EXPECT_TRUE(current.compare_exchange_strong(expected, b));
    EXPECT_TRUE(current.exchange(a) == b);
}

TEST(ImapMaildir, FoldersAndNames) {
    Dir dir("folders");
    imap::maildir_backend md{sgcl::string(dir.path)};
    md.add_user("alice");
    ASSERT_TRUE(md.create("alice", "Mr. Smith/Zażółć", imap::special_use::archive));
    EXPECT_TRUE(fs::is_directory(dir.path + "/alice/.Mr&AC4- Smith.Za&AXwA8wFCAQc-/cur"));
    EXPECT_TRUE(fs::exists(dir.path + "/alice/.Mr&AC4- Smith.Za&AXwA8wFCAQc-/maildirfolder"));
    auto boxes = md.mailboxes("alice");
    ASSERT_TRUE(boxes);
    bool found = false;
    for (const auto& b : *boxes) {
        if (text(b.name) == "Mr. Smith/Zażółć") {
            found = true;
            EXPECT_TRUE(b.has_attribute(sgcl::string("\\Archive")));
        }
    }
    EXPECT_TRUE(found);
    EXPECT_FALSE(md.create("alice", "Mr. Smith/Zażółć", ""));
    EXPECT_FALSE(md.create("alice", "INBOX", ""));
    EXPECT_FALSE(md.create("alice", "bad//name", ""));
    EXPECT_FALSE(md.create("alice", "wild*", ""));
    ASSERT_TRUE(md.subscribe("alice", "Mr. Smith/Zażółć", true));
    ASSERT_TRUE(md.subscribe("alice", "Gone", true));
    EXPECT_TRUE(contains(slurp(dir.path + "/alice/subscriptions"), "Mr. Smith/Zażółć\n"));
    boxes = md.mailboxes("alice");
    int nonexistent = 0;
    for (const auto& b : *boxes) {
        nonexistent += b.has_attribute(sgcl::string("\\NonExistent"));
    }
    EXPECT_EQ(nonexistent, 1);
    ASSERT_TRUE(md.rename("alice", "Mr. Smith", "Mrs. Smith"));   // a parent never made: its children renamed
    EXPECT_TRUE(fs::is_directory(dir.path + "/alice/.Mrs&AC4- Smith.Za&AXwA8wFCAQc-"));
    ASSERT_TRUE(md.remove("alice", "Mrs. Smith/Zażółć"));
    EXPECT_FALSE(fs::exists(dir.path + "/alice/.Mrs&AC4- Smith.Za&AXwA8wFCAQc-"));
    EXPECT_FALSE(md.remove("alice", "INBOX"));
    EXPECT_FALSE(md.open("alice", "Nowhere"));
    // the parsers of names
    std::string n;
    EXPECT_TRUE(d::folder_name_of("a&AC4-b.c", n));
    EXPECT_EQ(n, "a.b/c");
    EXPECT_FALSE(d::folder_name_of("a..b", n));
    EXPECT_FALSE(d::folder_name_of(".a", n));
    EXPECT_FALSE(d::folder_name_of("INBOX", n));
    EXPECT_FALSE(d::folder_name_of("a&-zz", n) && n != "a&zz");
    EXPECT_EQ(d::folder_dir_name("a.b/c"), "a&AC4-b.c");
    std::string base, letters;
    d::split_file_name("123.M4P5.host,S=10:2,SRa", base, letters);
    EXPECT_EQ(base, "123.M4P5.host,S=10");
    EXPECT_EQ(letters, "RSa");
    d::split_file_name("123.x:1,whatever", base, letters);
    EXPECT_TRUE(letters.empty());
    EXPECT_EQ(d::size_in_name("1.x,S=10,W=12", 3), 12u);
    EXPECT_EQ(d::size_in_name("1.x,S=10", 3), 10u);
    EXPECT_EQ(d::size_in_name("1.x", 3), 3u);
}

// A folder removed with a tree under it as deep as a path can name (made by
// another program: Maildir++ makes no such tree), on a thread of 128 KB of
// stack (DESIGN 545): the removal went down it a call a directory, past the
// end of the stack; now a loop, and everything goes, the folder renamed
// aside first and nothing of it left there
TEST(ImapMaildir, RemovesADeepTreeOnASmallStack) {
    Dir dir("deep");
    imap::maildir_backend md{sgcl::string(dir.path)};
    md.add_user("alice");
    ASSERT_TRUE(md.create("alice", "Deep", ""));
    const std::string folder = dir.path + "/alice/.Deep";
    ASSERT_TRUE(fs::is_directory(folder + "/cur"));
    // the name it is renamed to, "..DELETED.<pid>.<time>.<count>", is
    // longer than ".Deep": the tree is as deep as a path under a name of 40
    // bytes there can go
    const size_t levels = deep_tree::deepest(dir.path + "/alice/" + std::string(40, 'x'), "d", "leaf");
    ASSERT_GT(levels, 300u);
    ASSERT_TRUE(deep_tree::make_chain(folder, levels, "d", "leaf"));
    ASSERT_TRUE(fs::exists(folder + "/cur"));
    bool removed = false;
    small_stack::on_stack([&] { removed = bool(md.remove("alice", "Deep")); }, 128 * 1024);
    EXPECT_TRUE(removed);
    EXPECT_FALSE(fs::exists(folder));
    for (const auto& f : files(dir.path + "/alice")) {
        EXPECT_EQ(f.find("DELETED"), std::string::npos) << f;
    }
}

// Past what a path can name: the folder and everything in it removed, the
// removal through descriptors (io::remove_all), which no PATH_MAX stops
// (DESIGN 550; the removal by paths left the tree past it in a directory
// named ..DELETED.*, without a word)
TEST(ImapMaildir, RemovesATreePastWhatAPathNames) {
    Dir dir("deep-past");
    imap::maildir_backend md{sgcl::string(dir.path)};
    md.add_user("alice");
    ASSERT_TRUE(md.create("alice", "Deep", ""));
    const std::string folder = dir.path + "/alice/.Deep";
    // past the limit under the name it is renamed to, which is shorter than 40 bytes
    const size_t levels = deep_tree::deepest(dir.path + "/alice/" + std::string(40, 'x'), "d") + 20;
    ASSERT_TRUE(deep_tree::make_chain(folder, levels, "d", "leaf"));
    bool removed = false;
    small_stack::on_stack([&] { removed = bool(md.remove("alice", "Deep")); }, 128 * 1024);
    EXPECT_TRUE(removed);
    EXPECT_FALSE(fs::exists(folder));
    for (const auto& f : files(dir.path + "/alice")) {
        EXPECT_EQ(f.find("DELETED"), std::string::npos) << f;
        if (f.find("DELETED") != std::string::npos) {
            deep_tree::remove_chain(dir.path + "/alice/" + f, levels, "d");
        }
    }
}

// What cannot be deleted (a file in a directory of the folder that may not
// be written, made by another program) stays under the name the folder was
// renamed to, and the removal says so: the folder is gone from the store,
// the error the first one the deletion met (EACCES), its path that
// directory (a process that may write anything, root, deletes it all:
// skipped then)
TEST(ImapMaildir, RemovingAFolderNotDeletedWholeSaysSo) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes a directory of mode 0500";
    }
    Dir dir("undeletable");
    imap::maildir_backend md{sgcl::string(dir.path)};
    md.add_user("alice");
    ASSERT_TRUE(md.create("alice", "Kept", ""));
    const std::string folder = dir.path + "/alice/.Kept";
    ASSERT_EQ(::mkdir((folder + "/locked").c_str(), 0755), 0);
    write(folder + "/locked/f", "x");
    ASSERT_EQ(::chmod((folder + "/locked").c_str(), 0500), 0);
    auto r = md.remove("alice", "Kept");
    std::string left;
    for (const auto& f : files(dir.path + "/alice")) {
        if (f.find("..DELETED.") == 0) {
            left = dir.path + "/alice/" + f;
        }
    }
    ASSERT_FALSE(left.empty());
    ASSERT_EQ(::chmod((left + "/locked").c_str(), 0755), 0);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::permission_denied);
    EXPECT_EQ(text(r.error().path()), left);
    EXPECT_EQ(text(r.error().op()), "delete");
    EXPECT_FALSE(fs::exists(folder));
    auto boxes = md.mailboxes("alice");
    ASSERT_TRUE(boxes);
    for (const auto& b : *boxes) {
        EXPECT_NE(text(b.name), "Kept");
    }
    EXPECT_TRUE(fs::exists(left + "/locked/f"));
}

namespace {
    std::mutex delete_reports_lock;
    std::vector<std::string> delete_reports;   // what the server of DeleteOfAFolderNotRemovedWhole... gave on_error
}

// DESIGN 557: a DELETE whose folder left the store though something of it
// stayed on the disk (a file in a directory that may not be written) is a
// DELETE that took effect: OK to the client, the mailbox gone from LIST,
// the hub of a session that had it selected ended (BYE [NONEXISTENT]), and
// the leftover reported to the administrator through on_error, never to
// the client (a process that may write anything, root, deletes it all:
// skipped then)
TEST(ImapMaildir, DeleteOfAFolderNotRemovedWholeSucceedsAndIsReported) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes a directory of mode 0500";
    }
    Dir dir("delete-left");
    imap::maildir_backend md{sgcl::string(dir.path)};
    md.add_user("alice", "secret");
    ASSERT_TRUE(md.create("alice", "Kept", ""));
    const std::string folder = dir.path + "/alice/.Kept";
    ASSERT_EQ(::mkdir((folder + "/locked").c_str(), 0755), 0);
    write(folder + "/locked/f", "x");
    ASSERT_EQ(::chmod((folder + "/locked").c_str(), 0500), 0);
    {
        std::lock_guard<std::mutex> g(delete_reports_lock);
        delete_reports.clear();
    }
    std::string left;
    {
        Server s(md, false, [](net::imap::server& srv) {
            srv.on_error = [](const sgcl::string& what) {
                std::lock_guard<std::mutex> g(delete_reports_lock);
                delete_reports.push_back(std::string(what.as_string_view()));
            };
        });
        Raw a(s.port), b(s.port);
        a.login();
        b.login();
        EXPECT_TRUE(contains(b.cmd("s", "SELECT Kept"), "s OK"));
        std::string r = a.cmd("d", "DELETE Kept");
        EXPECT_TRUE(contains(r, "d OK")) << r;
        r = b.cmd("n", "NOOP");
        EXPECT_TRUE(contains(r, "* BYE [NONEXISTENT]")) << r;
        r = a.cmd("l", "LIST \"\" *");
        EXPECT_TRUE(contains(r, "l OK")) << r;
        EXPECT_FALSE(contains(r, "Kept")) << r;
        for (const auto& f : files(dir.path + "/alice")) {
            if (f.find("..DELETED.") == 0) {
                left = dir.path + "/alice/" + f;
            }
        }
    }
    ASSERT_FALSE(left.empty());
    ASSERT_EQ(::chmod((left + "/locked").c_str(), 0755), 0);
    std::lock_guard<std::mutex> g(delete_reports_lock);
    ASSERT_EQ(delete_reports.size(), 1u);
    EXPECT_TRUE(contains(delete_reports[0], "DELETE Kept")) << delete_reports[0];
    EXPECT_TRUE(contains(delete_reports[0], left)) << delete_reports[0];
}

TEST(ImapMaildir, WhatOtherProgramsDo) {
    Dir dir("outside");
    imap::maildir_backend md{sgcl::string(dir.path)};
    md.add_user("alice");
    ASSERT_TRUE(md.append("alice", "INBOX", message("ours")));
    const uint64_t rev0 = md.revision("alice", "INBOX");
    // an MTA's delivery: LF line ends, into tmp/ then new/
    write(dir.path + "/alice/tmp/1700000000.M1P1.mta", "Subject: from the mta\nFrom: x@y\n\nline\n");
    fs::rename(dir.path + "/alice/tmp/1700000000.M1P1.mta", dir.path + "/alice/new/1700000000.M1P1.mta");
    EXPECT_NE(md.revision("alice", "INBOX"), rev0);
    auto c = md.open("alice", "INBOX");
    ASSERT_TRUE(c);
    ASSERT_EQ(c->messages.size(), 2u);
    EXPECT_EQ(c->messages[1].uid, 2u);
    EXPECT_TRUE(files(dir.path + "/alice/new").empty());   // moved into cur/
    auto t = md.read("alice", "INBOX", 2);
    ASSERT_TRUE(t);
    EXPECT_EQ(text(*t), "Subject: from the mta\r\nFrom: x@y\r\n\r\nline\r\n");
    EXPECT_EQ(c->messages[1].size, t->size());   // the size as IMAP counts it
    // another MUA marks it seen by a rename
    const uint64_t before = c->messages[1].modseq;
    fs::rename(dir.path + "/alice/cur/1700000000.M1P1.mta:2,", dir.path + "/alice/cur/1700000000.M1P1.mta:2,S");
    c = md.open("alice", "INBOX");
    ASSERT_TRUE(c);
    EXPECT_TRUE(has_flag(c->messages[1], "\\Seen"));
    EXPECT_GT(c->messages[1].modseq, before);
    EXPECT_GE(c->highest_modseq, c->messages[1].modseq);
    // and removes it
    fs::remove(dir.path + "/alice/cur/1700000000.M1P1.mta:2,S");
    c = md.open("alice", "INBOX");
    ASSERT_TRUE(c);
    EXPECT_EQ(c->messages.size(), 1u);
    auto gone = md.read("alice", "INBOX", 2);
    ASSERT_FALSE(gone);
    EXPECT_EQ(gone.error().code(), imap::errc::expunged);
    // a broken list: rebuilt, with a new UIDVALIDITY
    const uint32_t validity = c->uid_validity;
    write(dir.path + "/alice/sgcl-uidlist", "garbage");
    c = md.open("alice", "INBOX");
    ASSERT_TRUE(c);
    EXPECT_EQ(c->messages.size(), 1u);
    EXPECT_NE(c->uid_validity, validity);
    EXPECT_TRUE(fs::exists(dir.path + "/alice/sgcl-uidlist.broken"));
}

TEST(ImapMaildir, TwoHandlesOneDirectory) {
    Dir dir("two");
    imap::maildir_backend a{sgcl::string(dir.path)};
    imap::maildir_backend b{sgcl::string(dir.path)};
    a.add_user("alice");
    std::vector<std::thread> ts;
    std::atomic<int> failures{0};
    for (int k = 0; k < 2; ++k) {
        ts.emplace_back([&, k] {
            for (int i = 0; i < 25; ++i) {
                auto r = (k ? b : a).append("alice", "INBOX", "Subject: x\r\n\r\ny\r\n");
                failures += !r;
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(failures.load(), 0);
    auto ca = a.open("alice", "INBOX");
    auto cb = b.open("alice", "INBOX");
    ASSERT_TRUE(ca && cb);
    EXPECT_EQ(ca->messages.size(), 50u);
    EXPECT_EQ(cb->messages.size(), 50u);
    std::vector<uint32_t> uids;
    for (const auto& m : ca->messages) {
        uids.push_back(m.uid);
    }
    std::sort(uids.begin(), uids.end());
    EXPECT_EQ(std::unique(uids.begin(), uids.end()), uids.end());
    EXPECT_EQ(uids.back(), 50u);
    EXPECT_EQ(ca->uid_validity, cb->uid_validity);
}

TEST(ImapMaildir, KeywordsRenameInboxQuota) {
    Dir dir("keywords");
    imap::maildir_backend md{sgcl::string(dir.path)};
    md.add_user("alice");
    auto r = md.append("alice", "INBOX", message("k"));
    ASSERT_TRUE(r);
    imap::flag_update u;
    u.uid = 1;
    u.flags = {sgcl::string("\\Answered"), sgcl::string("$Label1")};
    ASSERT_TRUE(md.store("alice", "INBOX", {u}));
    auto cur = files(dir.path + "/alice/cur");
    ASSERT_EQ(cur.size(), 1u);
    EXPECT_TRUE(contains(cur[0], ":2,Ra")) << cur[0];
    EXPECT_EQ(slurp(dir.path + "/alice/sgcl-keywords"), "0 $Label1\n");
    // 26 keywords, then the 27th refused
    for (int i = 2; i <= 26; ++i) {
        u.flags.push_back(sgcl::string("$L" + std::to_string(i)));
    }
    EXPECT_TRUE(md.store("alice", "INBOX", {u}));
    u.flags.push_back(sgcl::string("$TooMany"));
    auto over = md.store("alice", "INBOX", {u});
    ASSERT_FALSE(over);
    EXPECT_EQ(over.error().code(), imap::errc::limit);
    // copy keeps flags
    md.create("alice", "Copy", "");
    auto cp = md.copy("alice", "INBOX", {1}, "Copy");
    ASSERT_TRUE(cp);
    ASSERT_EQ(cp->size(), 1u);
    EXPECT_TRUE(has_flag((*cp)[0], "\\Answered"));
    // RENAME INBOX
    ASSERT_TRUE(md.rename("alice", "INBOX", "Old Inbox"));
    auto inbox = md.open("alice", "INBOX");
    ASSERT_TRUE(inbox);
    EXPECT_TRUE(inbox->messages.empty());
    auto old = md.open("alice", "Old Inbox");
    ASSERT_TRUE(old);
    EXPECT_EQ(old->messages.size(), 1u);
    // quota
    md.set_quota("alice", 0, 2);
    auto q = md.quota("alice");
    ASSERT_TRUE(q);
    EXPECT_EQ(q->messages_used, 2u);
    auto full = md.append("alice", "INBOX", message("over"));
    ASSERT_FALSE(full);
    EXPECT_EQ(full.error().code(), imap::errc::over_quota);
    auto e = md.expunge("alice", "Copy", {1});
    ASSERT_TRUE(e);
    EXPECT_TRUE(md.append("alice", "INBOX", message("fits")));
}

TEST(ImapMaildir, ServerHearsADeliveryOfAnotherProgram) {
    Dir dir("server");
    imap::maildir_backend md{sgcl::string(dir.path)};
    md.add_user("alice", "secret");
    Server s(md);
    imap::client::options o;
    o.security = imap::security::none;
    o.user = "alice";
    o.password = "secret";
    auto c = imap::client::connect(sgcl::string(s.address()), o);
    ASSERT_TRUE(c);
    ASSERT_TRUE(c->select("INBOX"));
    // another process's delivery: a file appearing in new/, no call into
    // this backend; the idling session finds it on its poll
    std::thread mta([&] {
        std::this_thread::sleep_for(100ms);
        write(dir.path + "/alice/tmp/1800000000.M2P2.mta", "Subject: polled\r\n\r\nx\r\n");
        fs::rename(dir.path + "/alice/tmp/1800000000.M2P2.mta", dir.path + "/alice/new/1800000000.M2P2.mta");
    });
    auto u = c->idle(30s);   // ended by the delivery; 30 s a net (RULES, tests under load), not a measure
    mta.join();
    ASSERT_TRUE(u) << text(u.error().message());
    ASSERT_FALSE(u->empty());
    EXPECT_EQ((*u)[0].kind, imap::update::kind::exists);
    auto m = c->fetch_message(1);
    ASSERT_TRUE(m);
    EXPECT_EQ(text(*m), "Subject: polled\r\n\r\nx\r\n");
    // a delivery through the backend (an SMTP handler's) wakes it at once
    std::thread smtp([&] {
        std::this_thread::sleep_for(100ms);
        md.append("alice", "INBOX", message("direct"));
    });
    auto u2 = c->idle(30s);
    smtp.join();
    ASSERT_TRUE(u2);
    ASSERT_FALSE(u2->empty());
}

TEST(ImapMaildir, UidlistParser) {
    struct M {
        uint32_t uid = 0;
        uint64_t modseq = 0;
        std::string base, letters;
    };
    std::vector<M> out;
    uint32_t v, n;
    uint64_t ms;
    EXPECT_TRUE(d::parse_uidlist("SGCL1 7 4 9\n1 2 S a.b\n3 9 - c.d\n", v, n, ms, out));
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[1].letters, "");
    EXPECT_EQ(v, 7u);
    for (const char* bad : {"", "SGCL1 7 4 9", "SGCL2 7 4 9\n", "SGCL1 0 4 9\n", "SGCL1 7 4 9\n3 1 - a\n2 1 - b\n", "SGCL1 7 4 9\n4 1 - a\n",
                            "SGCL1 7 4 9\n1 10 - a\n", "SGCL1 7 4 9\n1 1 S a/b\n", "SGCL1 7 4 9\n1 1 S\n", "SGCL1 7 4 9\n1 1 S! a\n", "SGCL1 7 4 9\n1 1 - a"}) {
        std::vector<M> o;
        EXPECT_FALSE(d::parse_uidlist(bad, v, n, ms, o)) << bad;
    }
    std::vector<std::string> kw;
    d::parse_keywords("0 $A\n1 $B\n3 $D\n", kw);
    EXPECT_EQ(kw.size(), 2u);
}
