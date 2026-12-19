//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of s3 (DESIGN 962, 974): what only reads its text takes a
// string_view — the client's endpoint (read by url::parse, its scheme, host
// and path kept apart), the bucket and the key a presigned URL is made of, the text
// put, async_put, upload_part or async_upload_part sends (the synchronous
// forms' copied once, beside a span form for bytes; the tasks' copied
// before they start, beside a slice form held without a copy, so that a
// string and a piece of one, which convert to the slice too, take the
// text family's template, as sftp's async_write_file: DESIGN 1007), a
// storage's directory, the bucket a
// server's program makes or gives rules — so every text a caller holds
// passes as it is, and a text built per call (a document node, a class with
// as_string() alone) passes through its as_string(), spelled at the call.
// What keeps its text takes const string&: every bucket, key, path and upload id a call hands to its coroutine, the address
// and root serve keeps, an error's fields.
#include <tests/net/s3/common.h>
#include <tests/expected_access.h>
#include <sgcl/core/mixin/text.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/file.h>

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <type_traits>

using namespace s3_test;

namespace {
    struct Viewed : sgcl::mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<sgcl::family::text>;
        char chars[16] = "bucket-a";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : sgcl::mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const { return string("bucket-a"); }
    };

    template<class A>
    concept ReadForms = requires(const A& a, const s3::client& c, const s3::server& srv, const string& k, const vector<s3::lifecycle_rule>& rules) {
        s3::client(a); s3::client(a, s3::options()); c.presign_get(a, a); c.presign_put(a, a); c.presign_get(a, a, 60 * second);
        c.put(k, k, a); c.put(k, k, a, s3::put_options()); c.async_put(k, k, a); c.async_put(k, k, a, s3::put_options()); c.upload_part(k, k, k, 1, a);
        c.async_upload_part(k, k, k, 1, a);
        s3::storage::directory(a); srv.create_bucket(a); srv.create_bucket(a, true); srv.set_lifecycle(a, rules);
    };

    template<class A>
    concept KeptForms = requires(const A& a, const s3::client& c, span<const byte> data, slice<const byte> owned, const vector<s3::key>& keys) {
        c.create_bucket(a); c.remove_bucket(a); c.bucket_exists(a); c.set_versioning(a, true); c.lifecycle(a);
        c.get(a, a); c.download(a, a, a); c.head(a, a); c.put(a, a, data); c.put(a, a, string_view()); c.async_put(a, a, owned); c.async_put(a, a, string_view()); c.upload(a, a, a);
        c.remove(a, a); c.remove(a, a, a); c.copy(a, a, a, a); c.list(a); c.list_versions(a); c.create_multipart(a, a);
        c.upload_part(a, a, a, 1, data); c.upload_part(a, a, a, 1, string_view()); c.async_upload_part(a, a, a, 1, owned);
        c.async_upload_part(a, a, a, 1, string_view()); c.complete_multipart(a, a, a, vector<pair<int, string>>());
        c.abort_multipart(a, a, a); c.list_parts(a, a, a); c.list_multipart_uploads(a); c.list_multipart_uploads(a, a);
        s3::serve(a, a, keys); s3::error(a, a, 400); s3::error(a, a, 400, a, a);
    };

    // The bytes of put and upload_part: a span, which no text converts to
    template<class B>
    concept PutsBytes = requires(const B& b, const s3::client& c, const string& k) { c.put(k, k, b); c.upload_part(k, k, k, 1, b); };

    // The bytes of the tasks, async_put and async_upload_part: a slice with
    // its owner, held as it is (DESIGN 1007); a span or a std::array, which
    // own nothing, refused
    template<class B>
    concept TasksBytes = requires(const B& b, const s3::client& c, const string& k) { c.async_put(k, k, b); c.async_upload_part(k, k, k, 1, b); };

    template<class A> struct RF { static constexpr bool value = ReadForms<A>; };
    template<class A> struct KF { static constexpr bool value = KeptForms<A>; };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<template<class> class C>
    constexpr bool kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                            && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class T>
    concept FromZero = requires { T(0); };

    template<class D>
    concept NodePresigns = requires(const D& j, const s3::client& c) { c.presign_get(j, j); };

    template<class D>
    concept NodePuts = requires(const D& j, const s3::client& c, const string& k) { c.put(k, k, j); };

    template<class D>
    concept NodeAsyncPuts = requires(const D& j, const s3::client& c, const string& k) { c.async_put(k, k, j); };

    // The path of a presigned URL, without the query that holds the time
    std::string path_of(const expected<string, s3::error>& u) {
        if (!u) {
            return "failed: " + str(u.error().code());
        }
        const std::string_view v = u->as_string_view();
        return std::string(v.substr(0, v.find('?')));
    }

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

TEST(S3StringForms, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<RF>);
    static_assert(!ReadForms<Built> && !ReadForms<int*> && !ReadForms<double>);
    static_assert(!NodePresigns<encoding::json> && !NodePuts<encoding::json> && !NodeAsyncPuts<encoding::json> && !NodeAsyncPuts<Built>);
    static_assert(requires(const encoding::json& j, const s3::client& c, const string& k) { c.presign_get(j.as_string(), j.as_string()); c.put(k, k, j.as_string()); c.async_put(k, k, j.as_string()); });
    // bytes take the span's form; a text never does, and no kind is ambiguous
    static_assert(PutsBytes<vector<byte>> && PutsBytes<slice<const byte>> && PutsBytes<span<const byte>> && PutsBytes<array<byte, 4>>);
    static_assert(TasksBytes<vector<byte>> && TasksBytes<slice<const byte>> && !TasksBytes<span<const byte>> && !TasksBytes<array<byte, 4>>);
    static_assert(!std::is_convertible_v<string, span<const byte>> && !std::is_convertible_v<string_slice, span<const byte>>);
}

TEST(S3StringForms, KeptFormsStayStrings) {
    static_assert(kept_text<KF> && KeptForms<Built>);
    static_assert(!KeptForms<std::string_view> && !std::is_convertible_v<std::string_view, string>);
    static_assert(requires(std::string_view sv) { requires KeptForms<decltype(string(sv))>; });
    static_assert(!KeptForms<std::nullptr_t>);
    // the endpoint's view refuses a null pointer and a literal 0, alone or
    // with options
    static_assert(!std::is_constructible_v<s3::client, std::nullptr_t> && !std::is_constructible_v<s3::client, std::nullptr_t, const s3::options&>);
    static_assert(!FromZero<s3::client> && !std::is_convertible_v<std::string_view, s3::client>);
}

// The endpoint from every kind, the view's own length taken
TEST(S3StringForms, EndpointReadsEveryKind) {
    all_alike(each_run_time_text(string("http://127.0.0.1:9000/base/"), [](const auto& e) { return path_of(s3::client(e).presign_get("b-1", "k")); }));
    EXPECT_EQ(path_of(s3::client(std::string_view("http://127.0.0.1:9000/base/junk", 26)).presign_get("b-1", "k")), "http://127.0.0.1:9000/base/b-1/k");
    EXPECT_THROW((void)s3::client(std::string_view("ftp://x")), std::invalid_argument);
    EXPECT_THROW((void)s3::client(string_view{}), std::invalid_argument);
}

// presign reads its bucket and key alike from every kind, the view's own
// length taken; a bad key from a view refused as from a string
TEST(S3StringForms, PresignReadsEveryKind) {
    s3::options o;
    o.credentials.access_key = "AKIAIOSFODNN7EXAMPLE";
    o.credentials.secret_key = "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY";
    const s3::client c("http://127.0.0.1:9000", o);
    all_alike(each_run_time_text(string("bucket-a"), [&](const auto& b) { return path_of(c.presign_get(b, "photos/a.jpg")); }));
    all_alike(each_run_time_text(string("photos/a.jpg"), [&](const auto& k) { return path_of(c.presign_put("bucket-a", k)); }));
    EXPECT_EQ(path_of(c.presign_get("bucket-a", "photos/a.jpg")), "http://127.0.0.1:9000/bucket-a/photos/a.jpg");
    EXPECT_EQ(path_of(c.presign_get(std::string_view("bucket-a/x", 8), std::string_view("photos/a.jpg.old", 12))), "http://127.0.0.1:9000/bucket-a/photos/a.jpg");
    EXPECT_EQ(path_of(c.presign_get("bucket-a", Viewed().as_string_view())), "http://127.0.0.1:9000/bucket-a/bucket-a");
    EXPECT_EQ(path_of(c.presign_get("bucket-a", "a/../b")), "failed: InvalidObjectName");
    EXPECT_EQ(path_of(c.presign_get(std::string_view("a/b"), "k")), "failed: InvalidBucketName");
    EXPECT_EQ(path_of(c.presign_get("bucket-a", string_view())), "failed: InvalidObjectName");   // no key
}

// put, async_put and upload_part send every kind's bytes, a view's too
TEST(S3StringForms, PutAndUploadPartReadEveryKind) {
    Fixture f;
    f.start();
    auto s3c = f.client();
    ASSERT_TRUE(s3c.create_bucket("bkt"));
    all_alike(each_run_time_text(string("hello"), [&](const auto& t) { return str(value_of(s3c.put("bkt", "k", t)).etag); }));
    EXPECT_EQ(str(value_of(s3c.put("bkt", "k", std::string_view("hello, world", 5))).etag), "5d41402abc4b2a76b9719d911017c592");   // MD5("hello"), RFC 1321
    EXPECT_EQ(str(*value_of(s3c.get("bkt", "k")).bytes()), "hello");
    EXPECT_EQ(str(value_of(s3c.put("bkt", "e", string_view())).etag), "d41d8cd98f00b204e9800998ecf8427e");   // MD5(""), RFC 1321
    all_alike(each_run_time_text(string("hello"), [&](const auto& t) { return str(value_of(s3c.async_put("bkt", "a", t).wait()).etag); }));
    EXPECT_EQ(str(value_of(s3c.async_put("bkt", "a", std::string_view("hello, world", 5)).wait()).etag), "5d41402abc4b2a76b9719d911017c592");
    EXPECT_EQ(str(value_of(s3c.async_put("bkt", "ae", string_view()).wait()).etag), "d41d8cd98f00b204e9800998ecf8427e");
    EXPECT_EQ(str(*value_of(s3c.get("bkt", "ae")).bytes()), "");
    const auto id = value_of(s3c.create_multipart("bkt", "m.bin"));
    all_alike(each_run_time_text(string("one part"), [&](const auto& t) { return value_of(s3c.upload_part("bkt", "m.bin", id, 1, t)); }));
    EXPECT_EQ(value_of(s3c.upload_part("bkt", "m.bin", id, 1, as_bytes("one part"))), value_of(s3c.upload_part("bkt", "m.bin", id, 1, "one part")));
}

// The server's program: a storage's directory, a bucket made and given rules
// from views
TEST(S3StringForms, ServerFormsReadEveryKind) {
    const auto dir = temp_dir("string-forms");
    const std::string root = (dir / "store").string() + "///";
    auto st = s3::storage::directory(std::string_view(root));
    ASSERT_TRUE(st.has_value());
    EXPECT_TRUE(std::filesystem::is_directory(dir / "store"));
    s3::server srv(*st, s3::server_options());
    ASSERT_TRUE(srv.create_bucket(std::string_view("made-by-view-x", 12)).has_value());
    EXPECT_EQ(st->buckets(), vector<string>({string("made-by-view")}));
    EXPECT_EQ(error_of(srv.create_bucket(string("made-by-view"))).code(), string("BucketAlreadyOwnedByYou"));
    EXPECT_EQ(error_of(srv.create_bucket(string_view())).code(), string("InvalidBucketName"));
    s3::lifecycle_rule rule;
    rule.id = "old";
    rule.expire_days = 3;
    EXPECT_TRUE(srv.set_lifecycle(std::string_view("made-by-view"), {rule}).has_value());
    EXPECT_EQ(error_of(srv.set_lifecycle("nowhere", {rule})).code(), string("NoSuchBucket"));
    srv.close();
    std::filesystem::remove_all(dir);
}

// The expected form of the tasks' text (DESIGN 1078, 1082): beside the text
// family's template of async_put and async_upload_part, a template takes
// `const expected<B, E>&` of such a text and forwards its value, so that
// async_put(b, k, io::read_text(p)) means async_put(b, k, *io::read_text(p)):
// the value's slice kept with its owner, an expected without a value thrown
// as bad_expected_access<E> with the error's message, at the call
namespace {
    struct Owned : sgcl::mixin::text<Owned> {   // a text of the program's with an as_slice() of its own
        using families = sgcl::families<sgcl::family::text>;
        string chars = string("bucket-a");
        string_slice as_slice() const noexcept { return chars.substr(0); }
    };

    template<class X>
    concept TasksTakeExpected = requires(const expected<X, io::error>& e, const s3::client& c, const string& k) {
        c.async_put(k, k, e); c.async_put(k, k, e, s3::put_options()); c.async_upload_part(k, k, k, 1, e);
    };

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

TEST(S3StringForms, TheTasksTakeAnExpectedOfTheirText) {
    // an expected of every member the slice form takes: a string, a piece,
    // the program's text with an as_slice() or a view of its own
    static_assert(TasksTakeExpected<string> && TasksTakeExpected<string_slice> && TasksTakeExpected<Owned> && TasksTakeExpected<Viewed>);
    // and of nothing else: a text the member form refuses (built per call),
    // a type outside the family, nothing at all
    static_assert(!TasksTakeExpected<Built> && !TasksTakeExpected<int> && !TasksTakeExpected<span<const byte>> && !TasksTakeExpected<void>);
    // a std::string, outside the family, goes where it went before: through
    // the expected's conversion to the view form, which copies it before the
    // task starts
    static_assert(TasksTakeExpected<std::string>);
}

// f(e) answers as f(*e); an expected without a value throws its error at the
// call, before a task is made
TEST(S3StringForms, TheTasksExpectedFormAnswersAsItsValue) {
    Fixture f;
    f.start();
    auto s3c = f.client();
    ASSERT_TRUE(s3c.create_bucket("bkt"));
    const expected<string, io::error> e = string("hello");
    const expected<string_slice, io::error> piece = string("<<hello>>").substr(2, 5);
    EXPECT_EQ(str(value_of(s3c.async_put("bkt", "e", e).wait()).etag), "5d41402abc4b2a76b9719d911017c592");   // MD5("hello"), RFC 1321
    EXPECT_EQ(str(value_of(s3c.async_put("bkt", "v", *e).wait()).etag), "5d41402abc4b2a76b9719d911017c592");
    EXPECT_EQ(str(value_of(s3c.async_put("bkt", "p", piece, s3::put_options()).wait()).etag), "5d41402abc4b2a76b9719d911017c592");
    EXPECT_EQ(str(*value_of(s3c.get("bkt", "e")).bytes()), "hello");
    EXPECT_EQ(str(*value_of(s3c.get("bkt", "p")).bytes()), "hello");
    const auto id = value_of(s3c.create_multipart("bkt", "m.bin"));
    EXPECT_EQ(value_of(s3c.async_upload_part("bkt", "m.bin", id, 1, e).wait()), value_of(s3c.async_upload_part("bkt", "m.bin", id, 1, *e).wait()));
    const expected<string, io::error> none = io::read_text(missing_text);
    ASSERT_FALSE(none);
    throws_the_error("async_put", [&] { (void)s3c.async_put("bkt", "n", none); });
    throws_the_error("async_put o", [&] { (void)s3c.async_put("bkt", "n", none, s3::put_options()); });
    throws_the_error("async_upload_part", [&] { (void)s3c.async_upload_part("bkt", "m.bin", id, 2, none); });
    EXPECT_FALSE(s3c.head("bkt", "n"));   // nothing was sent
}

// DESIGN 1085 (D2, the review of 1082): which form the call takes, not only
// that it compiles. A text of the program's whose characters lie in a vector
// it can change, kept by its own slice: async_put(b, k, e) and
// async_upload_part(…, e) take the value's slice at the call and keep it to
// the task, so a change of the value after the call and before the task
// runs is what is sent (the form of 1079's tests, tests/net/amqp/payload.cpp);
// a form through a view would have copied the characters at the call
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

TEST(S3StringForms, TheTasksExpectedFormKeepsTheValuesSlice) {
    Fixture f;
    f.start();
    auto s3c = f.client();
    ASSERT_TRUE(s3c.create_bucket("bkt"));
    expected<Changing, io::error> e = Changing("hello");
    auto put = s3c.async_put("bkt", "k", e);
    EXPECT_EQ(e->slices, 1);   // the member form: its slice, taken at the call
    e->chars[0] = 'j';         // the value's own characters, after the call and before the task runs
    EXPECT_EQ(str(value_of(put.wait()).etag), "7aa6991a62353dd2761280cf592542dc");   // MD5("jello"), python3 hashlib
    EXPECT_EQ(str(*value_of(s3c.get("bkt", "k")).bytes()), "jello");
    const auto id = value_of(s3c.create_multipart("bkt", "m.bin"));
    auto part = s3c.async_upload_part("bkt", "m.bin", id, 1, e);
    EXPECT_EQ(e->slices, 2);
    e->chars[0] = 'h';
    EXPECT_EQ(value_of(part.wait()), value_of(s3c.async_upload_part("bkt", "m.bin", id, 2, string("hello")).wait()));
}
