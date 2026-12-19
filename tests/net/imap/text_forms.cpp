//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of imap (DESIGN 962, 972): what only reads its text takes a
// string_view — a user and a mailbox's name a store looks up, in the
// contract of net::family::imap_backend, its table and the value
// imap::backend alike; the search criteria, which copy the text into the
// command they build; a capability, a flag, an attribute, a parameter, a
// section asked for; a sequence set read — so every text a caller holds
// passes as it is, and a text built per call (a document node, a class with
// as_string() alone) passes through its as_string(), spelled at the call.
// What keeps its text takes const string&: the name a create makes and its
// special use, the new name of a rename, a name subscribed, a message
// appended (memory_backend keeps each; the contract gives them so), a user
// added or given limits, the Maildir root, the client's commands (each hands
// the text to its coroutine) and a server's address. sequence_set's literal
// constructor refuses a null pointer, a literal 0 staying the number it was,
// and reads a char array to its first NUL or its end.
#include <sgcl/core/mixin/text.h>
#include <sgcl/encoding/json.h>
#include <sgcl/net/imap.h>
#include <tests/common/temp_dir.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <type_traits>

namespace {
    using namespace sgcl;
    namespace imap = sgcl::net::imap;

    struct Viewed : sgcl::mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<sgcl::family::text>;
        char chars[16] = "INBOX";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : sgcl::mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const { return string("INBOX"); }
    };

    // The user and the names a store reads, through each of the three forms
    // the library has: the two stores and the value (its table)
    template<class S, class A>
    concept StoreReads = requires(const S& m, const A& a, const string& k, const vector<imap::flag_update>& c, const vector<uint32_t>& u) {
        m.authenticate(a, a); m.mailboxes(a); m.create(a, k, k); m.remove(a, a); m.rename(a, a, k); m.subscribe(a, k, true);
        m.open(a, a); m.revision(a, a); m.uid_validity(a, a); m.read(a, a, 1u); m.append(a, a, k, vector<string>(), time::datetime());
        m.store(a, a, c, 0u); m.expunge(a, a, u, 0u); m.copy(a, a, u, a, 0u); m.quota(a);
    };

    // What the store may keep, in the same three forms
    template<class S, class A>
    concept StoreKeeps = requires(const S& m, string_view s, const A& a) {
        m.create(s, a, a); m.rename(s, s, a); m.subscribe(s, a, true); m.append(s, s, a, vector<string>(), time::datetime());
    };

    // maildir_backend keeps none of them: it writes them to the disk; its
    // root and its users' names it copies into its plain state, so it reads
    // them too
    template<class A>
    concept MaildirReads = requires(const imap::maildir_backend& m, const A& a) {
        m.create(a, a, a); m.rename(a, a, a); m.subscribe(a, a, true); m.append(a, a, a); m.path(a, a);
        m.add_user(a); m.add_user(a, a); m.set_quota(a, 1u, 1u); imap::maildir_backend(a);
    };

    template<class A>
    concept OtherReads = requires(const A& a, const imap::client& c, const imap::body_structure& b, const imap::message& msg, const imap::list_entry& e) {
        c.has(a); imap::criteria::keyword(a); imap::criteria::unkeyword(a); imap::criteria::from(a); imap::criteria::to(a);
        imap::criteria::cc(a); imap::criteria::bcc(a); imap::criteria::subject(a); imap::criteria::body(a); imap::criteria::text(a);
        imap::criteria::header(a, a); imap::sequence_set::parse(a); b.parameter(a); msg.section(a); msg.has_flag(a); e.has_attribute(a);
    };

    // What keeps its text, or hands it to a coroutine that keeps it
    template<class A>
    concept KeptForms = requires(const A& a, const imap::memory_backend& m, const imap::client& c,
                                 const imap::server& srv, const imap::sequence_set& uids) {
        m.add_user(a, "pw"); m.set_quota(a, 1u, 1u);
        imap::client::connect(a); c.list(a); c.status(a); c.create(a); c.create(a, a); c.remove(a); c.rename(a, a); c.subscribe(a);
        c.unsubscribe(a); c.select(a); c.examine(a); c.search(a); c.copy(uids, a); c.move(uids, a); c.append(a, a); c.quota(a);
        c.command(a); c.fetch_unseen(a); srv.async_serve(a); imap::detail::imap_error(imap::errc::no, a, a);
    };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    // the texts a const string& takes implicitly: every one but a
    // std::string_view, which DESIGN 985 makes explicit
    template<template<class> class C>
    constexpr bool kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                            && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class A> struct MR { static constexpr bool value = StoreReads<imap::memory_backend, A>; };
    template<class A> struct DR { static constexpr bool value = StoreReads<imap::maildir_backend, A> && MaildirReads<A>; };
    template<class A> struct BR { static constexpr bool value = StoreReads<imap::backend, A>; };
    template<class A> struct MK { static constexpr bool value = StoreKeeps<imap::memory_backend, A>; };
    template<class A> struct BK { static constexpr bool value = StoreKeeps<imap::backend, A>; };
    template<class A> struct OR { static constexpr bool value = OtherReads<A>; };
    template<class A> struct KF { static constexpr bool value = KeptForms<A>; };

    template<class T>
    concept FromNull = requires { T(nullptr); };

    template<class D>
    concept NodeOpens = requires(const D& j, const imap::memory_backend& m) { m.open(j, j); };

    template<class D>
    concept NodeSearches = requires(const D& j) { imap::criteria::from(j); };

    // The kinds of a text made at run time: a pointer, a mutable pointer, a
    // std::string, a string, a piece of a string, a view
    template<class F>
    auto each_run_time_text(const string& text, F&& f) {
        using R = decltype(f(text));
        vector<R> out;
        std::string std_text(text.data(), text.size());
        std::string mutable_copy = std_text;
        const string wrapped = string::concat("<<", text, ">>");
        const string_slice piece = wrapped.substr(2, text.size());
        out.push_back(f(std_text.c_str()));
        out.push_back(f(mutable_copy.data()));
        out.push_back(f(std_text));
        out.push_back(f(text));
        out.push_back(f(piece));
        out.push_back(f(std::string_view(std_text)));
        return out;
    }

    template<class R>
    void all_alike(const vector<R>& answers) {
        ASSERT_EQ(answers.size(), 6u);
        for (size_t i = 0; i < answers.size(); ++i) {
            EXPECT_EQ(answers[i], answers[3]) << "kind " << i;
        }
    }
}

TEST(ImapTextForms, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<MR> && every_text<DR> && every_text<BR> && every_text<OR>);
    static_assert(!StoreReads<imap::memory_backend, Built> && !StoreReads<imap::backend, Built> && !MaildirReads<Built> && !OtherReads<Built>);
    static_assert(!StoreReads<imap::memory_backend, int*> && !OtherReads<double>);
    // a document node is a text built per call: its as_string() at the call
    static_assert(!NodeOpens<encoding::json> && !NodeSearches<encoding::json>);
    static_assert(requires(const encoding::json& j, const imap::memory_backend& m) { m.open(j.as_string(), j.as_string()); imap::criteria::from(j.as_string()); });
}

TEST(ImapTextForms, KeptFormsStayStrings) {
    static_assert(kept_text<MK> && kept_text<BK> && kept_text<KF> && KeptForms<Built> && StoreKeeps<imap::backend, Built>);
    // a std::string_view reaches them through string(sv), a copy spelled at
    // the call: string converts from a view only explicitly (DESIGN 985)
    static_assert(!KeptForms<std::string_view> && !StoreKeeps<imap::memory_backend, std::string_view> && !StoreKeeps<imap::backend, std::string_view>);
    static_assert(!std::is_convertible_v<std::string_view, string>);
    static_assert(requires(std::string_view sv) { requires KeptForms<decltype(string(sv))> && StoreKeeps<imap::backend, decltype(string(sv))>; });
    static_assert(!KeptForms<std::nullptr_t>);
}

// The store's operations take every text alike, through each form, and a
// name kept is the caller's string itself
TEST(ImapTextForms, EveryKindReadsAlike) {
    imap::memory_backend mail;
    mail.add_user("alice", "pw");
    ASSERT_TRUE(mail.create("alice", "Work", "\\Archive").has_value());
    ASSERT_TRUE(mail.append("alice", "Work", "Subject: a\r\n\r\nbody\r\n", {string("\\Seen")}).has_value());
    const imap::backend b(mail);
    all_alike(each_run_time_text(string("alice"), [&](const auto& u) { return value_of(mail.open(u, "Work")).messages.size(); }));
    all_alike(each_run_time_text(string("Work"), [&](const auto& n) { return value_of(b.open("alice", n)).messages.size(); }));
    all_alike(each_run_time_text(string("Work"), [&](const auto& n) { return value_of(b.uid_validity("alice", n)); }));
    all_alike(each_run_time_text(string("Work"), [&](const auto& n) { return value_of(b.read("alice", n, 1u)); }));
    all_alike(each_run_time_text(string("pw"), [&](const auto& p) { return b.authenticate("alice", p); }));
    all_alike(each_run_time_text(string("alice"), [&](const auto& u) { return value_of(b.quota(u)).messages_used; }));
    EXPECT_EQ(value_of(b.open("alice", std::string_view("Work\0x", 4))).messages.size(), 1u);   // the view's own length, not a C string's
    EXPECT_EQ(error_of(b.open("alice", "Nowhere")).code(), imap::errc::nonexistent);
    EXPECT_EQ(error_of(b.open("alice", "Nowhere")).path(), string("Nowhere"));   // the name an error reports, copied on the failure path
    // an empty view is no name, as an empty string was
    EXPECT_FALSE(b.open("alice", string_view()).has_value());
    EXPECT_FALSE(b.remove("alice", "INBOX").has_value());
    // the name created is the string given: the store keeps that object
    const string name("Kept");
    ASSERT_TRUE(b.create("alice", name, string()).has_value());
    bool found = false;
    const auto boxes = b.mailboxes("alice");   // named: a range-for over value_of of a temporary dangles (pitfall 1)
    ASSERT_TRUE(boxes.has_value());
    for (const auto& e : *boxes) {
        found |= e.name == name && e.name.data() == name.data();
    }
    EXPECT_TRUE(found);
    // the criteria built alike from every kind
    all_alike(each_run_time_text(string("carol"), [](const auto& s) { return imap::criteria::from(s).to_string(); }));
    all_alike(each_run_time_text(string("$Forwarded"), [](const auto& s) { return imap::criteria::keyword(s).to_string(); }));
    all_alike(each_run_time_text(string("X-Tag"), [](const auto& s) { return imap::criteria::header(s, s).to_string(); }));
    EXPECT_EQ(imap::criteria::from("carol").to_string(), string("FROM \"carol\""));
    EXPECT_EQ(imap::criteria::from(string_view()).to_string(), string("FROM \"\""));
    // the questions of the values
    imap::message msg;
    msg.flags = {string("\\Seen"), string("$Forwarded")};
    msg.sections = {pair<string, string>(string("HEADER"), string("h"))};
    imap::list_entry e;
    e.attributes = {string("\\HasChildren")};
    imap::body_structure part;
    part.parameters = {pair<string, string>(string("charset"), string("utf-8"))};
    all_alike(each_run_time_text(string("\\seen"), [&](const auto& f) { return msg.has_flag(f); }));
    all_alike(each_run_time_text(string("header"), [&](const auto& s) { return msg.section(s); }));
    all_alike(each_run_time_text(string("\\haschildren"), [&](const auto& a) { return e.has_attribute(a); }));
    all_alike(each_run_time_text(string("CHARSET"), [&](const auto& n) { return part.parameter(n); }));
    EXPECT_TRUE(msg.has_flag("\\SEEN"));
    EXPECT_FALSE(msg.has_flag(string_view()));
    EXPECT_EQ(part.parameter("charset"), string("utf-8"));
    all_alike(each_run_time_text(string("1:4,7"), [](const auto& t) { return imap::sequence_set::parse(t).value().to_string(); }));
}

// maildir_backend reads every text for the call: a view of any kind, the
// same mailbox
TEST(ImapTextForms, MaildirReadsEveryKind) {
    sgcl_test::TempDir dir("imap-forms");
    const imap::maildir_backend md(string(dir.str()));
    ASSERT_TRUE(md.add_user("alice").has_value());
    ASSERT_TRUE(md.create("alice", std::string_view("Work"), "").has_value());
    ASSERT_TRUE(md.append("alice", "Work", std::string_view("Subject: a\r\n\r\nbody\r\n")).has_value());
    all_alike(each_run_time_text(string("Work"), [&](const auto& n) { return value_of(md.open("alice", n)).messages.size(); }));
    all_alike(each_run_time_text(string("alice"), [&](const auto& u) { return value_of(md.uid_validity(u, "Work")); }));
    all_alike(each_run_time_text(string("Work"), [&](const auto& n) { return md.path("alice", n); }));
    EXPECT_EQ(error_of(md.open("alice", "Nowhere")).path(), string("Nowhere"));
    EXPECT_EQ(error_of(md.open("../x", "INBOX")).path(), string("../x"));   // a user's name that is not one of a directory
}

// sequence_set's literal constructor: explicit, a null pointer refused, a
// literal 0 the number it was (imap::last, "*"), a string and a view alike
TEST(ImapTextForms, LiteralConstructorRefusesNull) {
    static_assert(!FromNull<imap::sequence_set>);
    static_assert(!FromNull<imap::maildir_backend> && std::is_constructible_v<imap::maildir_backend, string_view>);   // its root a view (DESIGN 972)
    static_assert(std::is_constructible_v<imap::sequence_set, int> && std::is_convertible_v<int, imap::sequence_set>);
    static_assert(std::is_constructible_v<imap::sequence_set, const char*> && std::is_constructible_v<imap::sequence_set, string>);
    static_assert(std::is_constructible_v<imap::sequence_set, string_view> && std::is_constructible_v<imap::sequence_set, const char (&)[4]>);
    static_assert(!std::is_convertible_v<string_view, imap::sequence_set> && !std::is_convertible_v<const char*, imap::sequence_set>);
    static_assert(!std::is_convertible_v<string, imap::sequence_set>);
    EXPECT_EQ(imap::sequence_set(0).to_string(), string("*"));
    EXPECT_EQ(imap::sequence_set(7).to_string(), string("7"));
    EXPECT_EQ(imap::sequence_set("1:4,7").to_string(), string("1:4,7"));
    EXPECT_EQ(imap::sequence_set(string("1:4,7")).to_string(), string("1:4,7"));
    EXPECT_EQ(imap::sequence_set(string_view("1:4,7")).to_string(), string("1:4,7"));
    EXPECT_THROW(imap::sequence_set("abc"), std::invalid_argument);
    // no text, an empty view: not a set, as an empty string was not
    EXPECT_FALSE(imap::sequence_set::parse(string_view()).has_value());
    EXPECT_FALSE(imap::sequence_set::parse(std::string_view("1:4\0", 4)).has_value());   // the view's own length: a NUL is no character of a set
    EXPECT_THROW(imap::sequence_set{string_view()}, std::invalid_argument);   // braces: a statement T(string_view()) declares a function
}

// A char array is read up to its first NUL or its end, never past (DESIGN
// 980): an array filled to the brim, with no NUL, followed in memory by more
// text that would change the set if a strlen read on into it
namespace {
    template<size_t N>
    struct Unterminated {
        char text[N];      // the text, no NUL
        char after[16];    // what lies after it in memory, NUL-terminated
    };

    template<size_t M>
    Unterminated<M - 1> unterminated(const char (&text)[M], const char* after) {
        Unterminated<M - 1> u{};
        for (size_t i = 0; i + 1 < M; ++i) {
            u.text[i] = text[i];
        }
        for (size_t i = 0; after[i] != 0 && i + 1 < sizeof u.after; ++i) {
            u.after[i] = after[i];
        }
        return u;
    }
}

TEST(ImapTextForms, ArraysAreReadToTheirEnd) {
    static_assert(std::is_constructible_v<imap::sequence_set, char (&)[8]> && !std::is_convertible_v<const char (&)[8], imap::sequence_set>);
    auto set = unterminated("1:4", ",7:9");
    EXPECT_EQ(imap::sequence_set(set.text).to_string(), string("1:4"));
    EXPECT_FALSE(imap::sequence_set(set.text).contains(8));
    // a NUL inside the array ends the text
    const char with_nul[] = "1:4\0,7";
    EXPECT_EQ(imap::sequence_set(with_nul).to_string(), string("1:4"));
}
