//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net's interface value (DESIGN 783, MIXINS.md §9): imap::backend, the store
// of a server, made from every form — a memory_backend or a maildir_backend
// (the state bound: two of one handle the same store, the handle may go
// first), a tracked_ptr and a root_ptr to a store of the program's, a
// unique_ptr temporary, a temporary — and refusing an lvalue of a plain
// store; every operation of the contract through the value on each, the
// optional ones with has_x(); kept in a managed object past a collection; a
// cycle through it collected; the empty value (a null pointer) and the
// servers refusing it; the destructor zeroing the object word (RULES 3.5);
// an imap::server over a store of the program's, end to end.
#include <tests/types.h>
#include <tests/expected_access.h>
#include <tests/net/imap/helpers.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/pop3.h>
#include <sgcl/time/datetime.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <new>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace imap = sgcl::net::imap;
namespace IF = sgcl::net::family;
using sgcl_test::imap::Raw;
using sgcl_test::imap::Server;

namespace {
    // A store of the program's with the line and the contract alone: the
    // inner memory store's methods, no optional ones
    struct MinStore {
        using families = sgcl::families<IF::imap_backend>;
        imap::memory_backend inner;
        tracked_ptr<std::atomic<int>> appends = make_tracked<std::atomic<int>>(0);

        auto mailboxes(string_view u) { return inner.mailboxes(u); }
        auto create(string_view u, const string& n, const string& s) { return inner.create(u, n, s); }
        auto remove(string_view u, string_view n) { return inner.remove(u, n); }
        auto rename(string_view u, string_view f, const string& t) { return inner.rename(u, f, t); }
        auto subscribe(string_view u, const string& n, bool on) { return inner.subscribe(u, n, on); }
        auto open(string_view u, string_view n) { return inner.open(u, n); }
        auto read(string_view u, string_view n, uint32_t uid) { return inner.read(u, n, uid); }
        auto store(string_view u, string_view n, const vector<imap::flag_update>& c) { return inner.store(u, n, c, 0); }
        auto expunge(string_view u, string_view n, const vector<uint32_t>& uids) { return inner.expunge(u, n, uids, 0); }
        auto append(string_view u, string_view n, const string& m, const vector<string>& f, const time::datetime& d) {
            ++*appends;
            return inner.append(u, n, m, f, d);
        }
    };

    // The same with the optional operations: authenticate, revision,
    // quota, a checked store and expunge, its own copy
    struct FullStore : MinStore {
        bool authenticate(string_view u, string_view p) { return inner.authenticate(u, p); }
        uint64_t revision(string_view u, string_view n) { return inner.revision(u, n); }
        auto quota(string_view u) { return inner.quota(u); }
        auto store(string_view u, string_view n, const vector<imap::flag_update>& c, uint32_t v) { return inner.store(u, n, c, v); }
        auto expunge(string_view u, string_view n, const vector<uint32_t>& uids, uint32_t v) { return inner.expunge(u, n, uids, v); }
        auto copy(string_view u, string_view f, const vector<uint32_t>& uids, string_view t, uint32_t v) { return inner.copy(u, f, uids, t, v); }
        using MinStore::store;
        using MinStore::expunge;
    };

    // The methods and no line: refused
    struct NoLine {
        imap::memory_backend inner;
        auto mailboxes(string_view u) { return inner.mailboxes(u); }
        auto create(string_view u, const string& n, const string& s) { return inner.create(u, n, s); }
        auto remove(string_view u, string_view n) { return inner.remove(u, n); }
        auto rename(string_view u, string_view f, const string& t) { return inner.rename(u, f, t); }
        auto subscribe(string_view u, const string& n, bool on) { return inner.subscribe(u, n, on); }
        auto open(string_view u, string_view n) { return inner.open(u, n); }
        auto read(string_view u, string_view n, uint32_t uid) { return inner.read(u, n, uid); }
        auto store(string_view u, string_view n, const vector<imap::flag_update>& c, uint32_t v) { return inner.store(u, n, c, v); }
        auto expunge(string_view u, string_view n, const vector<uint32_t>& uids, uint32_t v) { return inner.expunge(u, n, uids, v); }
        auto append(string_view u, string_view n, const string& m, const vector<string>& f, const time::datetime& d) { return inner.append(u, n, m, f, d); }
    };

    // The managed object that keeps a backend past the call, and the cycle
    struct Holder {
        imap::backend mail = imap::backend(tracked_ptr<MinStore>());
    };

    struct BackStore : MinStore {
        tracked_ptr<Holder> back;
    };

    time::datetime when() {
        return time::datetime::from_unix(1700000000, time::zone::utc());
    }

    // Every operation of the contract through the value, and the optional
    // ones as has_x() says: the number of answers that held
    int every_operation(const imap::backend& b) {
        int n = 0;
        n += bool(b.create("alice", "Box", ""));
        n += bool(b.subscribe("alice", "Box", true));
        auto boxes = b.mailboxes("alice");
        n += boxes && boxes->size() == 2;   // INBOX and Box
        auto added = b.append("alice", "Box", "Subject: x\r\n\r\ny\r\n", {}, when());
        n += bool(added);
        auto opened = b.open("alice", "Box");
        n += opened && opened->messages.size() == 1;
        n += bool(b.uid_validity("alice", "Box"));
        auto text = b.read("alice", "Box", added->uid);
        n += text && text->as_string_view().find("y") != std::string_view::npos;
        n += bool(b.store("alice", "Box", {imap::flag_update{added->uid, {string("\\Seen")}}}, 0));
        auto copied = b.copy("alice", "Box", {added->uid}, "INBOX", 0);
        n += copied && copied->size() == 1;
        n += bool(b.expunge("alice", "Box", {added->uid}, 0));
        n += bool(b.rename("alice", "Box", "Other"));
        n += bool(b.remove("alice", "Other"));
        if (b.has_authenticate()) {
            n += b.authenticate("alice", "secret") && !b.authenticate("alice", "wrong");
        } else {
            EXPECT_THROW((void)b.authenticate("alice", "secret"), std::logic_error);
        }
        if (b.has_revision()) {
            n += b.revision("alice", "INBOX") > 0;
        } else {
            EXPECT_THROW((void)b.revision("alice", "INBOX"), std::logic_error);
        }
        if (b.has_quota()) {
            n += bool(b.quota("alice"));
        } else {
            EXPECT_THROW((void)b.quota("alice"), std::logic_error);
        }
        return n;
    }
}

// ---------------------------------------------------------------- membership and the forms, at compile time
static_assert(sgcl::req::declares<imap::backend, IF::imap_backend>);   // the value is a store itself
static_assert(sgcl::req::declares<MinStore, IF::imap_backend> && sgcl::req::declares<FullStore, IF::imap_backend>);
static_assert(!sgcl::req::declares<NoLine, IF::imap_backend>);
static_assert(sizeof(imap::backend) == 3 * sizeof(void*));
static_assert(!std::is_trivially_destructible_v<imap::backend>);
static_assert(std::is_nothrow_constructible_v<imap::backend, const imap::memory_backend&>);
static_assert(std::is_nothrow_constructible_v<imap::backend, imap::memory_backend&>);
static_assert(std::is_nothrow_constructible_v<imap::backend, imap::maildir_backend&&>);
static_assert(std::is_nothrow_constructible_v<imap::backend, const tracked_ptr<MinStore>&>);
static_assert(std::is_nothrow_constructible_v<imap::backend, const root_ptr<MinStore>&>);
static_assert(std::is_nothrow_constructible_v<imap::backend, sgcl::unique_ptr<MinStore>&&>);
static_assert(std::is_constructible_v<imap::backend, MinStore&&>);
static_assert(std::is_nothrow_constructible_v<imap::backend, imap::backend&>);   // a value lvalue is copied
static_assert(!std::is_constructible_v<imap::backend, MinStore&>);              // an lvalue of a plain store
static_assert(!std::is_constructible_v<imap::backend, const MinStore&>);
static_assert(!std::is_constructible_v<imap::backend, sgcl::unique_ptr<MinStore>&>);
static_assert(!std::is_constructible_v<imap::backend, MinStore*>);
static_assert(!std::is_constructible_v<imap::backend, NoLine&&>);
static_assert(!std::is_constructible_v<imap::backend, const tracked_ptr<NoLine>&>);
static_assert(!std::is_constructible_v<imap::backend, int>);
static_assert(!std::is_constructible_v<imap::backend, string>);

// ---------------------------------------------------------------- every form, every operation
TEST(NetFamiliesValues_Tests, ABackendFromEveryForm) {
    // a handle of the library's: its state bound, two of one handle the same store
    imap::memory_backend mail;
    mail.add_user("alice", "secret");
    imap::backend a(mail);
    imap::backend b{imap::memory_backend(mail)};
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a == imap::backend());   // another memory store of its own
    EXPECT_EQ(every_operation(a), 15);
    EXPECT_TRUE(a.has_authenticate() && a.has_revision() && a.has_quota() && a.has_copy() && a.has_expunge_check());

    const auto root = sgcl_test::imap::scratch_dir("families-values");
    {
        imap::maildir_backend md{sgcl::string(root)};
        ASSERT_TRUE(md.add_user("alice", "secret"));
        imap::backend m(md);
        EXPECT_TRUE(m == imap::backend(md));
        EXPECT_EQ(every_operation(m), 15);
    }
    std::filesystem::remove_all(root);

    // a store of the program's: a tracked_ptr, a root_ptr, a unique_ptr
    // temporary, a temporary; without the optional operations, and with them
    tracked_ptr<MinStore> own = make_tracked<MinStore>();
    own->inner.add_user("alice", "secret");
    imap::backend p(own);
    EXPECT_EQ(every_operation(p), 12);   // authenticate, revision, quota: logic_error
    EXPECT_EQ(own->appends->load(), 2);  // the append and the copy's, read and appended by the value
    EXPECT_FALSE(p.has_authenticate() || p.has_revision() || p.has_quota() || p.has_copy() || p.has_expunge_check());
    EXPECT_TRUE(p == imap::backend(own));

    root_ptr<FullStore> rooted(make_tracked<FullStore>());
    rooted->inner.add_user("alice", "secret");
    imap::backend r(rooted);
    EXPECT_EQ(every_operation(r), 15);
    EXPECT_TRUE(r.has_copy() && r.has_expunge_check());

    auto u = make_tracked<FullStore>();
    u->inner.add_user("alice", "secret");
    imap::backend taken(std::move(u));
    EXPECT_EQ(every_operation(taken), 15);

    FullStore temp;
    temp.inner.add_user("alice", "secret");
    imap::backend boxed{FullStore(temp)};   // copied into an object of its own: its inner handle shares temp's state
    EXPECT_EQ(every_operation(boxed), 15);
    EXPECT_FALSE(boxed == imap::backend(FullStore(temp)));
}

// ---------------------------------------------------------------- the empty value
TEST(NetFamiliesValues_Tests, AnEmptyBackend) {
    imap::backend e(tracked_ptr<MinStore>{});
    EXPECT_FALSE(bool(e));
    EXPECT_TRUE(e == imap::backend(sgcl::unique_ptr<MinStore>()));
    EXPECT_FALSE(bool(imap::backend(root_ptr<MinStore>())));
    const std::string message = "sgcl::net::imap::backend: an operation on an empty value (default-constructed)";
    try {
        (void)e.mailboxes("alice");
        ADD_FAILURE() << "mailboxes of an empty backend threw nothing";
    } catch (const std::logic_error& x) {
        EXPECT_EQ(x.what(), message);
    }
    EXPECT_THROW((void)e.has_quota(), std::logic_error);
    EXPECT_THROW((void)e.append("a", "b", "c", {}, when()), std::logic_error);
    EXPECT_TRUE(bool(imap::backend()));   // the default: a memory store of its own

    // the servers refuse it when they serve, before anything is made
    net::imap::server srv;
    srv.backend = e;
    EXPECT_THROW((void)srv.async_serve("127.0.0.1:0"), std::invalid_argument);
    net::pop3::server pop;
    pop.backend = e;
    EXPECT_THROW((void)pop.async_serve("127.0.0.1:0"), std::invalid_argument);
}

// ---------------------------------------------------------------- kept past the call, and a cycle collected (DoD 10)
TEST(NetFamiliesValues_Tests, ABackendKeepsItsStorePastTheCallAndACycleIsCollected) {
    tracked_ptr<Holder> h;
    imap::memory_backend reader;
    off_frame([&] {
        imap::memory_backend m;
        m.add_user("alice", "secret");
        reader = m;
        h = make_tracked<Holder>(Holder{.mail = imap::backend(m)});
    });
    collector::force_collect(true);
    off_frame([&] {
        EXPECT_TRUE(bool(h->mail.append("alice", "INBOX", "Subject: k\r\n\r\nkept\r\n", {}, when())));
        h->mail = imap::backend(FullStore());
    });
    collector::force_collect(true);
    off_frame([&] {
        EXPECT_TRUE(h->mail.has_quota());   // the temporary's object, kept by the value alone
    });
    EXPECT_EQ(reader.open("alice", "INBOX")->messages.size(), 1u);

    // a cycle: the program's object holds the value, the value's store holds
    // the program's object; nothing of either survives. Watched by weak
    // pointers to the cycle's own objects, not by the process's live count,
    // which other tests' garbage dying meanwhile moves (the stage close's
    // run under the thread sanitizer: 5896 live after the cycle against
    // 5899 before it)
    weak_ptr<Holder> holder_gone;
    weak_ptr<BackStore> store_gone;
    weak_ptr<std::atomic<int>> count_gone;   // an object the store holds
    off_frame([&] {
        h = nullptr;
        tracked_ptr<Holder> holder = make_tracked<Holder>();
        tracked_ptr<BackStore> s = make_tracked<BackStore>();
        s->back = holder;
        holder->mail = imap::backend(s);
        (void)holder->mail.mailboxes("alice");
        holder_gone = holder;
        store_gone = s;
        count_gone = s->appends;
    });
    collector::force_collect(true);
    EXPECT_TRUE(holder_gone.expired());
    EXPECT_TRUE(store_gone.expired());
    EXPECT_TRUE(count_gone.expired());
}

// ---------------------------------------------------------------- the destructor zeroes the object word (RULES 3.5)
// A backend destroyed in a slot the collector still reads must root
// nothing. Looked at through the raw storage. On 2983263e5 imap::backend was
// one tracked word over a virtual adapter: the form did not exist
TEST(NetFamiliesValues_Tests, TheDestructorZeroesTheObjectWord) {
    auto word_after_death = [](const imap::backend& x) {
        alignas(imap::backend) unsigned char room[sizeof(imap::backend)];
        imap::backend* v = new (room) imap::backend(x);
        void* alive = nullptr;
        std::memcpy(&alive, room + sizeof(void*), sizeof alive);
        v->~backend();
        void* dead = nullptr;
        std::memcpy(&dead, room + sizeof(void*), sizeof dead);
        EXPECT_NE(alive, nullptr);
        EXPECT_EQ(dead, nullptr);
    };
    word_after_death(imap::backend());
    word_after_death(imap::backend(make_tracked<MinStore>()));
}

// ---------------------------------------------------------------- a server over a store of the program's, end to end
TEST(NetFamiliesValues_Tests, AServerOverAProgramsStore) {
    tracked_ptr<FullStore> own = make_tracked<FullStore>();
    own->inner.add_user("alice", "secret");
    {
        Server s{imap::backend(own)};
        Raw c(s.port);
        c.login();
        EXPECT_NE(c.cmd("A1", "LIST \"\" \"*\"").find("A1 OK"), std::string::npos);
        const std::string m = "Subject: e2e\r\n\r\nbody\r\n";
        c.send("A2 APPEND INBOX {" + std::to_string(m.size()) + "}\r\n");
        EXPECT_EQ(c.line().rfind("+", 0), 0u);
        c.send(m + "\r\n");
        EXPECT_NE(c.until("A2").find("A2 OK"), std::string::npos);
        EXPECT_EQ(s.srv.backend, imap::backend(own));   // the program may ask the store the server holds
    }
    EXPECT_EQ(own->appends->load(), 1);
    EXPECT_EQ(own->inner.open("alice", "INBOX")->messages.size(), 1u);
}
