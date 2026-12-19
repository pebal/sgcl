//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net: the families of package families-errors (DESIGN 655). The errors of
// the protocols in the family of the errors (grpc::error, oauth2::error,
// s3::error: their `families` line, family::error; DESIGN 794: no base); sftp::file_info beside
// io::file_info (io::mixin::file_status, its questions carried once); the
// readers of server-sent events (net::family::event_stream_reader:
// event_reader, event_source); the callers of JSON-RPC
// (net::family::jsonrpc_caller: client, peer, the thread's form of notify
// carried once by mixin::jsonrpc_caller); the stores of mail of an IMAP
// server (net::family::imap_backend: memory_backend, maildir_backend, a
// program's store with the line; DESIGN 783: nominal), and imap::backend
// takes only what is one.
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/core/req.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net/http.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net/net.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/s3.h>
#include <sgcl/net/sftp.h>
#include <sgcl/time/datetime.h>

#include <atomic>
#include <concepts>
#include <type_traits>
#include <utility>

using namespace sgcl;
namespace imap = sgcl::net::imap;
namespace rpc = sgcl::net::jsonrpc;
using encoding::json;

namespace {
    // A program's store with the methods of a backend, each the inner
    // memory_backend's: the store and expunge with the UIDVALIDITY
    struct ProgramStore {
        using families = sgcl::families<net::family::imap_backend>;   // DESIGN 783: a store of the program's declares the family
        imap::memory_backend inner;
        tracked_ptr<std::atomic<int>> appends = make_tracked<std::atomic<int>>(0);

        auto mailboxes(string_view u) { return inner.mailboxes(u); }
        auto create(string_view u, const string& n, const string& s) { return inner.create(u, n, s); }
        auto remove(string_view u, string_view n) { return inner.remove(u, n); }
        auto rename(string_view u, string_view f, const string& t) { return inner.rename(u, f, t); }
        auto subscribe(string_view u, const string& n, bool on) { return inner.subscribe(u, n, on); }
        auto open(string_view u, string_view n) { return inner.open(u, n); }
        auto read(string_view u, string_view n, uint32_t uid) { return inner.read(u, n, uid); }
        auto store(string_view u, string_view n, const vector<imap::flag_update>& c, uint32_t v) { return inner.store(u, n, c, v); }
        auto expunge(string_view u, string_view n, const vector<uint32_t>& uids, uint32_t v) { return inner.expunge(u, n, uids, v); }
        auto append(string_view u, string_view n, const string& m, const vector<string>& f, const time::datetime& d) {
            ++*appends;
            return inner.append(u, n, m, f, d);
        }
    };

    // The forms without the UIDVALIDITY, a plain mod-sequence their result
    struct PlainStore : ProgramStore {
        expected<uint64_t, io::error> store(string_view u, string_view n, const vector<imap::flag_update>& c) {
            auto r = inner.store(u, n, c, 0);
            if (!r) {
                return unexpected(r.error());
            }
            return r->modseq;
        }

        expected<uint64_t, io::error> expunge(string_view u, string_view n, const vector<uint32_t>& uids) {
            auto r = inner.expunge(u, n, uids, 0);
            if (!r) {
                return unexpected(r.error());
            }
            return r->modseq;
        }
    };

    // No append: no backend
    struct NoAppend {
        using families = sgcl::families<net::family::imap_backend>;   // the line, not the contract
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
    };

    // A read that gives no message's text
    struct BadRead : ProgramStore {
        int read(string_view, string_view, uint32_t) { return 0; }
    };

    // A store of the four arguments that gives what no store gives (a text):
    // the server would call it (the form with the UIDVALIDITY wins), so the
    // good form of three does not save it. A number would do: it is taken
    // as a plain mod-sequence, as before
    struct BadCheckedStore : PlainStore {
        string store(string_view, string_view, const vector<imap::flag_update>&, uint32_t) { return string(); }
        using PlainStore::store;
    };

    // The methods of a store and no line: refused (nominal, DESIGN 783)
    struct NoLineStore {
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

    struct NumberStore : PlainStore {
        uint64_t store(string_view, string_view, const vector<imap::flag_update>&, uint32_t) { return 1; }
        using PlainStore::store;
    };

    // A store written against the contract before DESIGN 972: every text a
    // const string&. A string is not made of a view implicitly (DESIGN 985),
    // so the user and the names the contract now gives as string_view reach
    // none of its methods: refused, line or not
    struct OldFormStore {
        using families = sgcl::families<net::family::imap_backend>;
        imap::memory_backend inner;
        auto mailboxes(const string& u) { return inner.mailboxes(u); }
        auto create(const string& u, const string& n, const string& s) { return inner.create(u, n, s); }
        auto remove(const string& u, const string& n) { return inner.remove(u, n); }
        auto rename(const string& u, const string& f, const string& t) { return inner.rename(u, f, t); }
        auto subscribe(const string& u, const string& n, bool on) { return inner.subscribe(u, n, on); }
        auto open(const string& u, const string& n) { return inner.open(u, n); }
        auto read(const string& u, const string& n, uint32_t uid) { return inner.read(u, n, uid); }
        auto store(const string& u, const string& n, const vector<imap::flag_update>& c, uint32_t v) { return inner.store(u, n, c, v); }
        auto expunge(const string& u, const string& n, const vector<uint32_t>& uids, uint32_t v) { return inner.expunge(u, n, uids, v); }
        auto append(const string& u, const string& n, const string& m, const vector<string>& f, const time::datetime& d) { return inner.append(u, n, m, f, d); }
    };

    // One reading form left as it was (open's user a const string&): no
    // store, the contract gives the user as a view
    struct OldUserStore : ProgramStore {
        auto open(const string& u, string_view n) { return inner.open(u, n); }
    };

    // A store that keeps no text may take every one as a view (as
    // maildir_backend does): a string converts to a view
    struct ViewOnlyStore {
        using families = sgcl::families<net::family::imap_backend>;
        imap::memory_backend inner;
        auto mailboxes(string_view u) { return inner.mailboxes(u); }
        auto create(string_view u, string_view n, string_view s) { return inner.create(u, string(n), string(s)); }
        auto remove(string_view u, string_view n) { return inner.remove(u, n); }
        auto rename(string_view u, string_view f, string_view t) { return inner.rename(u, f, string(t)); }
        auto subscribe(string_view u, string_view n, bool on) { return inner.subscribe(u, string(n), on); }
        auto open(string_view u, string_view n) { return inner.open(u, n); }
        auto read(string_view u, string_view n, uint32_t uid) { return inner.read(u, n, uid); }
        auto store(string_view u, string_view n, const vector<imap::flag_update>& c, uint32_t v) { return inner.store(u, n, c, v); }
        auto expunge(string_view u, string_view n, const vector<uint32_t>& uids, uint32_t v) { return inner.expunge(u, n, uids, v); }
        auto append(string_view u, string_view n, string_view m, const vector<string>& f, const time::datetime& d) { return inner.append(u, n, string(m), f, d); }
    };

    // The optional operations in the form before DESIGN 972 (the user or a
    // name a const string&) on a store whose contract is in the new one: it
    // declares the family, and its value's table refuses each old form by a
    // static_assert naming it (tests/net/compile_fail/imap_old_*.cpp reach
    // them); here the forms the asserts look for, both directions
    struct OldOptionalStore : ViewOnlyStore {
        bool authenticate(const string& u, string_view p) { return inner.authenticate(u, p); }
        uint64_t revision(const string& u, const string& n) { return inner.revision(u, n); }
        auto uid_validity(const string& u, const string& n) { return inner.uid_validity(u, n); }
        auto quota(const string& u) { return inner.quota(u); }
        auto copy(const string& u, const string& f, const vector<uint32_t>& x, const string& to, uint32_t v) { return inner.copy(u, f, x, to, v); }
    };

    // A plain store and expunge in the new form beside checked ones in the
    // old: the table would take the plain ones and drop the UIDVALIDITY check
    struct OldCheckedStore : ViewOnlyStore {
        auto store(string_view u, string_view n, const vector<imap::flag_update>& c) { return inner.store(u, n, c, 0); }
        auto store(const string& u, const string& n, const vector<imap::flag_update>& c, uint32_t v) { return inner.store(u, n, c, v); }
        auto expunge(string_view u, string_view n, const vector<uint32_t>& x) { return inner.expunge(u, n, x, 0); }
        auto expunge(const string& u, const string& n, const vector<uint32_t>& x, uint32_t v) { return inner.expunge(u, n, x, v); }
        auto copy(const string& u, const string& f, const vector<uint32_t>& x, const string& to) { return inner.copy(u, f, x, to); }
    };

    // The same operations in the new form: none refused, each in the table
    struct NewOptionalStore : ViewOnlyStore {
        bool authenticate(string_view u, string_view p) { return inner.authenticate(u, p); }
        uint64_t revision(string_view u, string_view n) { return inner.revision(u, n); }
        auto uid_validity(string_view u, string_view n) { return inner.uid_validity(u, n); }
        auto quota(string_view u) { return inner.quota(u); }
        auto copy(string_view u, string_view f, const vector<uint32_t>& x, string_view to, uint32_t v) { return inner.copy(u, f, x, to, v); }
    };

    // The password a const string& (the form before DESIGN 772): refused
    // the same way since DESIGN 988
    struct OldPasswordStore : ViewOnlyStore {
        bool authenticate(string_view u, const string& p) { return inner.authenticate(u, p); }
    };

    // Any caller of JSON-RPC: the notification through the mixin's form
    expected<void, io::error> ping(const sgcl::req::declares<net::family::jsonrpc_caller> auto& c) {
        return c.notify("ping", json::array({json(1)}));
    }

    // Any reader of an event stream: the last id it gave
    string last_id(const sgcl::req::declares<net::family::event_stream_reader> auto& r) {
        return r.last_event_id();
    }

    std::pair<net::connection, net::connection> connected_pair() {
        auto l = net::tcp::listen("127.0.0.1:0").value();
        auto accepted = async::spawn([](net::listener l) -> async::task<expected<net::connection, io::error>> { co_return co_await l.async_accept(); }(l));
        auto a = net::tcp::connect(l.local_endpoint().to_string()).value();
        auto b = accepted.wait().value();
        (void)l.close();
        return {a, b};
    }
}

// The errors
static_assert(req::declares<net::grpc::error, family::error>);
static_assert(req::declares<net::oauth2::error, family::error>);
static_assert(req::declares<net::s3::error, family::error>);
static_assert(!req::declares<rpc::error, family::error>);    // an error object of the protocol, its message a field: what a method answers
static_assert(!req::declares<net::errc, family::error>);
static_assert(!req::declares<net::grpc::code, family::error>);
static_assert(std::equality_comparable<net::s3::error>);   // its own ==, as before
static_assert(!std::equality_comparable<net::grpc::error>);
static_assert(!std::equality_comparable<net::oauth2::error>);

// What a stat says: the server's beside the disk's
static_assert(sgcl::req::declares<net::sftp::file_info, io::family::file_status>);
static_assert(sgcl::req::declares<io::file_info, io::family::file_status>);
static_assert(!sgcl::req::declares<net::sftp::attributes, io::family::file_status>);
static_assert(!sgcl::req::declares<net::sftp::file_system_info, io::family::file_status>);
static_assert(std::is_aggregate_v<net::sftp::file_info>);

// The readers of server-sent events
static_assert(sgcl::req::declares<net::http::event_reader, net::family::event_stream_reader>);
static_assert(sgcl::req::declares<net::http::event_source, net::family::event_stream_reader>);
static_assert(!sgcl::req::declares<net::http::event_stream, net::family::event_stream_reader>);   // the writer of one
static_assert(!sgcl::req::declares<net::http::event, net::family::event_stream_reader>);
static_assert(sizeof(net::http::event_reader) == 8 && sizeof(net::http::event_source) == 8);

// The callers of JSON-RPC
static_assert(sgcl::req::declares<rpc::client, net::family::jsonrpc_caller>);
static_assert(sgcl::req::declares<rpc::peer, net::family::jsonrpc_caller>);
static_assert(!sgcl::req::declares<rpc::methods, net::family::jsonrpc_caller>);   // what the other side calls
static_assert(!sgcl::req::declares<net::http::client, net::family::jsonrpc_caller>);
static_assert(sizeof(rpc::client) == 8 && sizeof(rpc::peer) == 8);
static_assert(std::same_as<decltype(std::declval<const rpc::client&>().notify("m")), expected<void, io::error>>);
static_assert(std::same_as<decltype(std::declval<const rpc::peer&>().notify("m", json())), expected<void, io::error>>);

// The stores of mail: the library's two and the program's, by the line and the contract
static_assert(sgcl::req::declares<imap::memory_backend, net::family::imap_backend>);
static_assert(sgcl::req::declares<imap::maildir_backend, net::family::imap_backend>);
static_assert(sgcl::req::declares<ProgramStore, net::family::imap_backend>);
static_assert(sgcl::req::declares<PlainStore, net::family::imap_backend>);
static_assert(!sgcl::req::declares<NoLineStore, net::family::imap_backend>);   // the methods and no line (DESIGN 648 made it structural; DESIGN 783 nominal)
static_assert(net::family::imap_backend::contract<NoLineStore>);
static_assert(!sgcl::req::declares<NoAppend, net::family::imap_backend>);
static_assert(!sgcl::req::declares<BadRead, net::family::imap_backend>);
static_assert(!sgcl::req::declares<BadCheckedStore, net::family::imap_backend>);
static_assert(sgcl::req::declares<NumberStore, net::family::imap_backend>);
static_assert(!sgcl::req::declares<int, net::family::imap_backend>);
// the text forms of DESIGN 972: a user and a name read are string_view, what a
// store may keep a const string&; a store of the old forms is no store now
static_assert(!sgcl::req::declares<OldFormStore, net::family::imap_backend> && !net::family::imap_backend::contract<OldFormStore>);
static_assert(!sgcl::req::declares<OldUserStore, net::family::imap_backend>);
static_assert(sgcl::req::declares<ViewOnlyStore, net::family::imap_backend>);
static_assert(std::is_constructible_v<imap::backend, ViewOnlyStore> && !std::is_constructible_v<imap::backend, OldFormStore>);
namespace imap_detail = imap::detail;
static_assert(sgcl::req::declares<OldOptionalStore, net::family::imap_backend> && sgcl::req::declares<OldCheckedStore, net::family::imap_backend>);
static_assert(imap_detail::OldAuthenticate<OldOptionalStore> && imap_detail::OldRevision<OldOptionalStore> && imap_detail::OldUidValidity<OldOptionalStore>
              && imap_detail::OldQuota<OldOptionalStore> && imap_detail::OldCheckedCopy<OldOptionalStore>);
static_assert(imap_detail::OldCheckedStore<OldCheckedStore> && imap_detail::OldCheckedExpunge<OldCheckedStore> && imap_detail::OldPlainCopy<OldCheckedStore>);
static_assert(!imap_detail::OldAuthenticate<NewOptionalStore> && !imap_detail::OldRevision<NewOptionalStore> && !imap_detail::OldUidValidity<NewOptionalStore>
              && !imap_detail::OldQuota<NewOptionalStore> && !imap_detail::OldCheckedCopy<NewOptionalStore> && !imap_detail::OldPlainCopy<NewOptionalStore>
              && !imap_detail::OldCheckedStore<NewOptionalStore> && !imap_detail::OldCheckedExpunge<NewOptionalStore>);
// a store without the optional operations has none in an old form either
static_assert(!imap_detail::OldAuthenticate<ViewOnlyStore> && !imap_detail::OldRevision<ViewOnlyStore> && !imap_detail::OldUidValidity<ViewOnlyStore>
              && !imap_detail::OldQuota<ViewOnlyStore> && !imap_detail::OldCheckedCopy<ViewOnlyStore> && !imap_detail::OldPlainCopy<ViewOnlyStore>
              && !imap_detail::OldCheckedStore<ViewOnlyStore> && !imap_detail::OldCheckedExpunge<ViewOnlyStore>);
// the password's old form (a const string&) is refused too (DESIGN 772, 988)
static_assert(imap_detail::OldAuthenticate<OldPasswordStore> && !imap_detail::ViewAuthenticate<OldPasswordStore>);
static_assert(sgcl::req::handle<imap::memory_backend> && sgcl::req::handle<imap::maildir_backend>);
static_assert(sgcl::req::declares<imap::backend, net::family::imap_backend>);   // the value is a store itself (DESIGN 783)
// imap::backend takes what is one, and nothing else (before, any type: the
// error came from inside its instantiation); a store of the program's as a
// temporary, never as an lvalue (DESIGN 783: make_tracked and the tracked_ptr)
static_assert(std::is_constructible_v<imap::backend, imap::memory_backend>);
static_assert(std::is_constructible_v<imap::backend, imap::maildir_backend>);
static_assert(std::is_constructible_v<imap::backend, ProgramStore>);
static_assert(!std::is_constructible_v<imap::backend, ProgramStore&>);
static_assert(std::is_constructible_v<imap::backend, const tracked_ptr<ProgramStore>&>);
static_assert(std::is_convertible_v<PlainStore, imap::backend>);
static_assert(!std::is_constructible_v<imap::backend, NoAppend>);
static_assert(!std::is_constructible_v<imap::backend, BadRead>);
static_assert(!std::is_constructible_v<imap::backend, NoLineStore>);
static_assert(!std::is_constructible_v<imap::backend, int>);
static_assert(!std::is_constructible_v<imap::backend, string>);
static_assert(std::is_copy_constructible_v<imap::backend>);

TEST(NetFamiliesErrors_Tests, TheServersFileInfoAnswersThroughTheMixin) {
    for (auto t : {io::file_type::unknown, io::file_type::regular, io::file_type::directory, io::file_type::symlink, io::file_type::fifo}) {
        net::sftp::file_info f{.name = "x", .type = t};
        EXPECT_EQ(f.is_regular(), t == io::file_type::regular);
        EXPECT_EQ(f.is_directory(), t == io::file_type::directory);
        EXPECT_EQ(f.is_symlink(), t == io::file_type::symlink);
    }
    net::sftp::file_info none{};
    EXPECT_FALSE(none.is_regular() || none.is_directory() || none.is_symlink());
}

TEST(NetFamiliesErrors_Tests, AnEventReaderThroughTheRequirement) {
    tracked_ptr b = make_tracked<io::buffer>(sgcl::string("id: 7\ndata: a\n\ndata: b\n\n"));
    net::http::event_reader r{io::reader(b)};
    EXPECT_EQ(last_id(r), string());   // nothing read yet
    auto first = r.next();
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(first->has_value());
    EXPECT_EQ(last_id(r), string("7"));
    auto second = r.next();
    ASSERT_TRUE(second.has_value() && second->has_value());
    EXPECT_EQ(last_id(r), string("7"));   // kept across events
    auto end = r.next();
    ASSERT_TRUE(end.has_value());
    EXPECT_FALSE(end->has_value());
}

// The thread's form of notify, carried by the mixin, over a peer and over a
// client: the other side gets the notification, nothing answered
TEST(NetFamiliesErrors_Tests, ANotificationThroughTheMixinsForm) {
    auto [a, b] = connected_pair();
    std::atomic<int> pings{0};
    rpc::methods m;
    m.add_notification("ping", [&](const json& p) {
        if (p[0].as_int(0) == 1) {
            ++pings;
        }
    });
    rpc::peer::options so;
    so.methods = m;
    auto server = rpc::peer::connect(b, so);
    auto client = rpc::peer::connect(a);
    ASSERT_TRUE(ping(client).has_value());
    ASSERT_TRUE(client.notify("ping", json::array({json(1)})).has_value());
    // the call after the notifications answers after them: they were read first
    m.add("echo", [](const json& p) -> expected<json, rpc::error> { return p; });
    ASSERT_TRUE(client.call("echo", json::array({})).has_value());
    EXPECT_EQ(pings.load(), 2);
    (void)client.close();
    (void)server.close();
    // A peer closed: the notification fails as before, with the error of the connection
    EXPECT_FALSE(ping(client).has_value());

    // over HTTP: the service's 204 taken
    std::atomic<int> http_pings{0};
    rpc::methods hm;
    hm.add_notification("ping", [&](const json&) { ++http_pings; });
    net::http::server srv;
    srv.route("/rpc", [hm](net::http::request r, net::http::response_writer w) { return hm.async_serve(r, w); });
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto serving = async::spawn(srv.async_serve(l));
    rpc::client c(string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/rpc"));
    ASSERT_TRUE(ping(c).has_value());
    EXPECT_EQ(http_pings.load(), 1);
    srv.close();
    (void)serving.wait();
}

// A program's store held by imap::backend: the server's calls reach its
// methods, the forms without the UIDVALIDITY with a plain mod-sequence too
TEST(NetFamiliesErrors_Tests, AProgramsStoreAsABackend) {
    tracked_ptr<PlainStore> store = make_tracked<PlainStore>();
    store->inner.add_user("alice", "secret");
    imap::backend b(store);
    const imap::backend& held = b;
    auto boxes = held.mailboxes("alice");
    ASSERT_TRUE(boxes.has_value());
    ASSERT_EQ(boxes->size(), 1u);
    auto added = held.append("alice", "INBOX", "Subject: x\r\n\r\ny\r\n", {}, time::datetime::from_unix(0, time::zone::utc()));
    ASSERT_TRUE(added.has_value());
    EXPECT_EQ(store->appends->load(), 1);
    auto stored = held.store("alice", "INBOX", {imap::flag_update{added->uid, {string("\\Seen")}}}, 0);
    ASSERT_TRUE(stored.has_value());
    EXPECT_GT(stored->modseq, 0u);
    EXPECT_EQ(stored->revision_before, 0u);   // a plain mod-sequence: no revisions given
    EXPECT_FALSE(held.has_expunge_check());
    auto gone = held.expunge("alice", "INBOX", {added->uid}, 0);
    ASSERT_TRUE(gone.has_value());
    // A copy of the handle is the same store
    imap::backend copy = b;
    EXPECT_TRUE(copy == held);
}

// The optional operations in the new form (DESIGN 972) reach the table: the
// value answers each flag true and calls the store's own
TEST(NetFamiliesErrors_Tests, NewOptionalFormsReachTheTable) {
    const NewOptionalStore store;
    store.inner.add_user("alice", "pw");
    const imap::backend b{NewOptionalStore(store)};   // a copy shares the inner store's state
    EXPECT_TRUE(b.has_authenticate() && b.has_revision() && b.has_quota() && b.has_copy() && b.has_expunge_check());
    EXPECT_TRUE(b.authenticate("alice", "pw"));
    EXPECT_FALSE(b.authenticate("alice", "wrong"));
    ASSERT_TRUE(b.uid_validity("alice", "INBOX").has_value());
}
