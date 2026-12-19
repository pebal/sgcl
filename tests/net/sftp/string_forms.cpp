//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of sftp (DESIGN 962, 974): the one form that only reads its
// text, has_extension, takes a string_view, so every text a caller holds
// passes as it is and a text built per call (a document node, a class with
// as_string() alone) passes through its as_string(), spelled at the call.
// Every path a client's call is given goes to the coroutine that sends it,
// which keeps it to the answer (and names it in an error), so the
// synchronous and the asynchronous forms keep const string& (DESIGN 971: a
// view would make a string per call); serve's root is read by ::stat (a
// NUL-ended text) and named in the session's errors, so it stays a string
// too. A std::string_view reaches the kept forms through string(sv).
#include <tests/expected_access.h>
#include <tests/net/ssh/helpers.h>
#include <sgcl/core/mixin/text.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/file.h>
#include <sgcl/net/sftp.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
    using namespace sgcl;
    using namespace sgcl_ssh_test;
    namespace sftp = sgcl::net::sftp;
    namespace ssh = sgcl::net::ssh;
    namespace fsys = std::filesystem;

    struct Viewed : sgcl::mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<sgcl::family::text>;
        char chars[32] = "posix-rename@openssh.com";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : sgcl::mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const { return string("posix-rename@openssh.com"); }
    };

    template<class A>
    concept ReadForms = requires(const A& a, const sftp::client& c) { c.has_extension(a); };

    // The paths a client sends, each kept by the coroutine its call starts,
    // and serve's root
    template<class A>
    concept KeptForms = requires(const A& a, const sftp::client& c, const ssh::server_session& s, const ssh::client::options& o,
                                 const slice<const byte>& data) {
        sftp::client::connect(a); sftp::client::connect(a, o);
        c.open(a); c.async_open(a); c.create(a); c.async_create(a); c.stat(a); c.async_stat(a); c.lstat(a); c.async_lstat(a);
        c.exists(a); c.async_exists(a); c.set_stat(a, sftp::attributes()); c.chmod(a, io::permissions(0644)); c.read_dir(a);
        c.async_read_dir(a); c.mkdir(a); c.mkdir_all(a); c.rmdir(a); c.remove(a); c.async_remove(a); c.remove_all(a); c.rename(a, a);
        c.async_rename(a, a); c.symlink(a, a); c.hard_link(a, a); c.read_link(a); c.real_path(a); c.stat_fs(a); c.read_file(a);
        c.async_read_file(a); c.read_text(a); c.write_file(a, data); c.async_write_file(a, data); c.upload(a, a); c.download(a, a);
        sftp::serve(s, a);
    };

    template<class A> struct RF { static constexpr bool value = ReadForms<A>; };
    template<class A> struct KF { static constexpr bool value = KeptForms<A>; };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    // the texts a const string& takes implicitly: every one but a
    // std::string_view, which DESIGN 985 makes explicit
    template<template<class> class C>
    constexpr bool kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                            && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class D>
    concept NodeAsks = requires(const D& j, const sftp::client& c) { c.has_extension(j); };
}

TEST(SftpStringForms, ReadOnlyFormTakesEveryText) {
    static_assert(every_text<RF>);
    static_assert(!ReadForms<Built> && !ReadForms<int*> && !ReadForms<double>);
    static_assert(!NodeAsks<encoding::json>);
    static_assert(requires(const encoding::json& j, const sftp::client& c) { c.has_extension(j.as_string()); });
}

TEST(SftpStringForms, PathFormsStayStrings) {
    static_assert(kept_text<KF> && KeptForms<Built>);
    static_assert(!KeptForms<std::string_view> && !std::is_convertible_v<std::string_view, string>);
    static_assert(requires(std::string_view sv) { requires KeptForms<decltype(string(sv))>; });
    static_assert(!KeptForms<std::nullptr_t>);
}

// has_extension from every kind of text, against the module's server; the
// view's own length counts
TEST(SftpStringForms, HasExtensionReadsEveryKind) {
    const auto root = temp_dir("sftp_string_forms");
    net::ssh::server srv;
    srv.host_keys = {key("ed25519")};
    srv.no_client_auth = true;
    const string r(std::string_view(root.string()));
    srv.handle([r](net::ssh::server_session s) {
        if (s.subsystem() == "sftp") {
            (void)sftp::serve(s, r);
        }
    });
    LocalServer server(srv);
    auto opts = client_options();
    opts.keys = {};
    auto c = sftp::client::connect(server.address(), opts);
    ASSERT_TRUE(c.has_value());
    const std::string name = "posix-rename@openssh.com";
    const string kept{std::string_view(name)};
    const string wrapped = string::concat("<<", kept, ">>");
    const string_slice piece = wrapped.substr(2, kept.size());
    const Viewed viewed;
    EXPECT_TRUE(c->has_extension("posix-rename@openssh.com"));
    EXPECT_TRUE(c->has_extension(name.c_str()));
    EXPECT_TRUE(c->has_extension(name));
    EXPECT_TRUE(c->has_extension(kept));
    EXPECT_TRUE(c->has_extension(piece));
    EXPECT_TRUE(c->has_extension(std::string_view(name)));
    EXPECT_TRUE(c->has_extension(viewed));
    EXPECT_TRUE(c->has_extension(Built().as_string()));
    EXPECT_FALSE(c->has_extension(std::string_view(name).substr(0, 12)));   // "posix-rename", the view's length
    EXPECT_FALSE(c->has_extension(string_view()));
    EXPECT_FALSE(c->has_extension("copy-data"));
    (void)c->close();
    fsys::remove_all(root);
}

// The expected form of the written text (DESIGN 1078, 1082): beside the text
// family's template of write_file and async_write_file, a template takes
// `const expected<B, E>&` of such a text and forwards its value, so that
// write_file(path, io::read_text(p)) means write_file(path, *io::read_text(p));
// an expected without a value throws bad_expected_access<E> with the error's
// message at the call, before a task is made
namespace {
    struct Owned : sgcl::mixin::text<Owned> {   // a text of the program's with an as_slice() of its own
        using families = sgcl::families<sgcl::family::text>;
        string chars = string("posix-rename@openssh.com");
        string_slice as_slice() const noexcept { return chars.substr(0); }
    };

    template<class X>
    concept WritesExpected = requires(const expected<X, io::error>& e, const sftp::client& c, const string& p) {
        c.write_file(p, e); c.write_file(p, e, io::permissions(0600)); c.async_write_file(p, e); c.async_write_file(p, e, io::permissions(0600));
    };

    std::string text_of(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    const char* const missing_text = "/nonexistent-sgcl-1082/text.txt";

    std::string missing_message() {
        return std::string(io::read_text(missing_text).error().message().as_string_view());
    }

    template<class F>
    void throws_the_error(const char* what, F f) {
        try {
            f();
            ADD_FAILURE() << what << ": nothing thrown";
        } catch (const bad_expected_access<io::error>& x) {
            EXPECT_EQ(std::string(x.what()), missing_message()) << what;
        } catch (...) {
            ADD_FAILURE() << what << ": another exception";
        }
    }
}

TEST(SftpStringForms, WriteFileTakesAnExpectedOfItsText) {
    // an expected of every member of the text family: a string, a piece,
    // the program's text with an as_slice(), a view or a built text of its own
    static_assert(WritesExpected<string> && WritesExpected<string_slice> && WritesExpected<Owned> && WritesExpected<Viewed> && WritesExpected<Built>);
    // and of nothing else: a type outside the family, nothing at all
    static_assert(!WritesExpected<int> && !WritesExpected<span<const byte>> && !WritesExpected<void>);
    // a std::string, outside the family, goes where it went before: through
    // the expected's conversion to the view form, which copies it
    static_assert(WritesExpected<std::string>);
}

// f(e) writes as f(*e); an expected without a value throws its error at the
// call and writes nothing
TEST(SftpStringForms, WriteFilesExpectedFormWritesItsValue) {
    const auto root = temp_dir("sftp_expected_forms");
    net::ssh::server srv;
    srv.host_keys = {key("ed25519")};
    srv.no_client_auth = true;
    const string r(std::string_view(root.string()));
    srv.handle([r](net::ssh::server_session s) {
        if (s.subsystem() == "sftp") {
            (void)sftp::serve(s, r);
        }
    });
    LocalServer server(srv);
    auto opts = client_options();
    opts.keys = {};
    auto c = sftp::client::connect(server.address(), opts);
    ASSERT_TRUE(c.has_value());
    const expected<string, io::error> e = string("hello, sftp");
    const expected<string_slice, io::error> piece = string("<<hello, sftp>>").substr(2, 11);
    const expected<Built, io::error> built = Built();
    EXPECT_TRUE(c->write_file("/e.txt", e));
    EXPECT_TRUE(c->write_file("/v.txt", *e));
    EXPECT_TRUE(c->async_write_file("/p.txt", piece, io::permissions(0600)).wait());
    EXPECT_TRUE(c->async_write_file("/b.txt", built).wait());
    EXPECT_EQ(text_of(value_of(c->read_file("/e.txt"))), "hello, sftp");
    EXPECT_EQ(text_of(value_of(c->read_file("/e.txt"))), text_of(value_of(c->read_file("/v.txt"))));
    EXPECT_EQ(text_of(value_of(c->read_file("/p.txt"))), "hello, sftp");
    EXPECT_EQ(text_of(value_of(c->read_file("/b.txt"))), "posix-rename@openssh.com");
    const expected<string, io::error> none = io::read_text(missing_text);
    ASSERT_FALSE(none);
    throws_the_error("write_file", [&] { (void)c->write_file("/n.txt", none); });
    throws_the_error("write_file p", [&] { (void)c->write_file("/n.txt", none, io::permissions(0600)); });
    throws_the_error("async_write_file", [&] { (void)c->async_write_file("/n.txt", none); });
    EXPECT_FALSE(fsys::exists(root / "n.txt"));   // nothing was written
    (void)c->close();
    fsys::remove_all(root);
}

// DESIGN 1085 (D2, the review of 1082): which form the call takes, not only
// that it compiles. A text of the program's whose characters lie in a vector
// it can change, kept by its own slice: the member form keeps that slice to
// the write (no copy), a form through a view would copy the characters at
// the call. write_file(path, e) takes the value's slice once, as
// write_file(path, *e) does (before 1082 an expected went through the view,
// a copy); async_write_file(path, e) keeps the slice until its task runs, so
// a change of the value after the call and before the task is what gets
// written (the form of 1079's tests, tests/net/amqp/payload.cpp)
namespace {
    struct Changing : sgcl::mixin::text<Changing> {
        using families = sgcl::families<sgcl::family::text>;
        vector<char> chars;
        mutable int slices = 0;   // the times the member's own slice was taken

        explicit Changing(std::string_view s) {
            for (char ch : s) {
                chars.push_back(ch);
            }
        }

        string_slice as_slice() const noexcept {
            ++slices;
            return chars.as_slice();
        }
    };
}

TEST(SftpStringForms, WriteFilesExpectedFormKeepsTheValuesSlice) {
    const auto root = temp_dir("sftp_expected_kept");
    net::ssh::server srv;
    srv.host_keys = {key("ed25519")};
    srv.no_client_auth = true;
    const string r(std::string_view(root.string()));
    srv.handle([r](net::ssh::server_session s) {
        if (s.subsystem() == "sftp") {
            (void)sftp::serve(s, r);
        }
    });
    LocalServer server(srv);
    auto opts = client_options();
    opts.keys = {};
    auto c = sftp::client::connect(server.address(), opts);
    ASSERT_TRUE(c.has_value());
    expected<Changing, io::error> e = Changing("hello, sftp");
    EXPECT_TRUE(c->write_file("/s.txt", e));
    EXPECT_EQ(e->slices, 1);   // the member form: its slice, taken once
    EXPECT_EQ(text_of(value_of(c->read_file("/s.txt"))), "hello, sftp");
    auto t = c->async_write_file("/a.txt", e);
    EXPECT_EQ(e->slices, 2);   // taken at the call, kept by the task
    e->chars[0] = 'j';         // the value's own characters, after the call and before the task runs
    ASSERT_TRUE(t.wait());
    EXPECT_EQ(text_of(value_of(c->read_file("/a.txt"))), "jello, sftp");
    (void)c->close();
    fsys::remove_all(root);
}
