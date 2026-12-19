//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of put, async_put and upload_part (DESIGN 662, 974): a
// literal, a char array, a char pointer, a std::string, a string, a piece of a
// string and a std::string_view each send the text's bytes, as the string's
// form does; bytes go as a span (the synchronous forms, copied once) or a
// slice<const byte> (the tasks, held with its owner, DESIGN 1007), a
// vector of bytes converting to both, unchanged. The synchronous forms
// read the text as a string_view beside the bytes' span, which no text
// converts to (DESIGN 974); the tasks take a string or a piece of one by
// its slice (no copy) and every other text as a view, copied before the
// task starts (DESIGN 1007).
#include <tests/net/s3/common.h>
#include <tests/common/text_kinds.h>

using namespace s3_test;
using sgcl_test::each_text;
using sgcl_test::same_as_string;

namespace {
    // The ETag of an answer (the MD5 of the bytes sent), or what failed
    template<class R>
    std::string etag_of(const R& r) {
        if (!r) {
            return "failed: " + str(r.error().message());
        }
        if constexpr (requires { r->etag; }) {
            return str(r->etag);
        } else {
            return str(*r);
        }
    }
}

TEST(S3TextSets_Tests, Put) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    auto answers = sgcl_test::each_text_and_view("hello", [&](const auto& t) {
        std::string etag = etag_of(s3.put("bkt", "k", t));
        return etag + "/" + str(*s3.get("bkt", "k")->bytes());
    });
    sgcl_test::same_as_string_and_view(answers);
    EXPECT_EQ(answers[sgcl_test::StringKind], "5d41402abc4b2a76b9719d911017c592/hello");   // MD5("hello"), RFC 1321
    EXPECT_EQ(etag_of(s3.put("bkt", "k", as_bytes("hello"))), "5d41402abc4b2a76b9719d911017c592");
}

TEST(S3TextSets_Tests, AsyncPut) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    auto answers = sgcl_test::each_text_and_view("hello", [&](const auto& t) {
        std::string etag = etag_of(s3.async_put("bkt", "k", t).wait());
        return etag + "/" + str(*s3.get("bkt", "k")->bytes());
    });
    sgcl_test::same_as_string_and_view(answers);
    EXPECT_EQ(answers[sgcl_test::StringKind], "5d41402abc4b2a76b9719d911017c592/hello");   // MD5("hello"), RFC 1321
    const std::string hello_text = "hello";   // as_bytes views it: named, so that it outlives the view
    const auto hello = as_bytes(hello_text);
    const vector<byte> bytes(hello.begin(), hello.end());
    EXPECT_EQ(etag_of(s3.async_put("bkt", "k", bytes).wait()), "5d41402abc4b2a76b9719d911017c592");
    EXPECT_EQ(etag_of(s3.async_put("bkt", "k", slice<const byte>(bytes)).wait()), "5d41402abc4b2a76b9719d911017c592");
    // the text is copied before the task starts: a temporary
    // std::string's, a view's of a buffer gone before the wait
    auto task = s3.async_put("bkt", "t", std::string("from a temporary"));
    sgcl::async::task<expected<s3::object_info, s3::error>> from_view;
    {
        std::string gone = "from a view of a buffer gone";
        from_view = s3.async_put("bkt", "v", std::string_view(gone));
        gone.assign(gone.size(), '#');
    }
    collector::force_collect(true);
    ASSERT_TRUE(task.wait());
    ASSERT_TRUE(from_view.wait());
    EXPECT_EQ(str(*s3.get("bkt", "t")->bytes()), "from a temporary");
    EXPECT_EQ(str(*s3.get("bkt", "v")->bytes()), "from a view of a buffer gone");
}

TEST(S3TextSets_Tests, UploadPart) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    auto id = s3.create_multipart("bkt", "m.bin");
    ASSERT_TRUE(id);
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("one part", [&](const auto& t) { return etag_of(s3.upload_part("bkt", "m.bin", *id, 1, t)); }));
    EXPECT_EQ(etag_of(s3.upload_part("bkt", "m.bin", *id, 1, as_bytes("one part"))),
              etag_of(s3.upload_part("bkt", "m.bin", *id, 1, "one part")));
}

// The bytes' forms at their boundaries (module review D3, DESIGN 1007): an
// empty body, one byte, a piece of a larger buffer, through the
// synchronous span (copied once) and the task's slice (held); a part the
// same; the task forms of upload_part's text, every kind
TEST(S3TextSets_Tests, BytesFormsAtTheirBoundaries) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    const std::string text = "0123456789";
    const span<const byte> all = as_bytes(text);
    ASSERT_TRUE(s3.put("bkt", "empty", all.first(0)));
    ASSERT_TRUE(s3.put("bkt", "one", all.first(1)));
    ASSERT_TRUE(s3.put("bkt", "piece", all.subspan(2, 3)));
    EXPECT_EQ(str(*s3.get("bkt", "empty")->bytes()), "");
    EXPECT_EQ(str(*s3.get("bkt", "one")->bytes()), "0");
    EXPECT_EQ(str(*s3.get("bkt", "piece")->bytes()), "234");
    const vector<byte> owner(all.begin(), all.end());
    const slice<const byte> whole(owner);
    ASSERT_TRUE(s3.async_put("bkt", "a_empty", whole.subslice(0, 0)).wait());
    ASSERT_TRUE(s3.async_put("bkt", "a_one", whole.subslice(9, 1)).wait());
    ASSERT_TRUE(s3.async_put("bkt", "a_piece", whole.subslice(4, 4)).wait());
    EXPECT_EQ(str(*s3.get("bkt", "a_empty")->bytes()), "");
    EXPECT_EQ(str(*s3.get("bkt", "a_one")->bytes()), "9");
    EXPECT_EQ(str(*s3.get("bkt", "a_piece")->bytes()), "4567");
    // a task holds its slice: the owner dropped by the caller before the wait
    sgcl::async::task<expected<s3::object_info, s3::error>> held;
    {
        vector<byte> gone(all.begin(), all.end());
        held = s3.async_put("bkt", "held", slice<const byte>(gone).subslice(1, 2));
    }
    collector::force_collect(true);
    ASSERT_TRUE(held.wait());
    EXPECT_EQ(str(*s3.get("bkt", "held")->bytes()), "12");
    auto id = s3.create_multipart("bkt", "m.bin");
    ASSERT_TRUE(id);
    EXPECT_EQ(etag_of(s3.upload_part("bkt", "m.bin", *id, 1, all.first(0))), "d41d8cd98f00b204e9800998ecf8427e");   // MD5(""), RFC 1321
    EXPECT_EQ(etag_of(s3.async_upload_part("bkt", "m.bin", *id, 1, whole.subslice(0, 0)).wait()), "d41d8cd98f00b204e9800998ecf8427e");
    EXPECT_EQ(etag_of(s3.upload_part("bkt", "m.bin", *id, 1, all.subspan(2, 3))), etag_of(s3.async_upload_part("bkt", "m.bin", *id, 1, whole.subslice(2, 3)).wait()));
    sgcl_test::same_as_string_and_view(
        sgcl_test::each_text_and_view("one part", [&](const auto& t) { return etag_of(s3.async_upload_part("bkt", "m.bin", *id, 1, t).wait()); }));
    EXPECT_EQ(etag_of(s3.async_upload_part("bkt", "m.bin", *id, 1, "one part").wait()), etag_of(s3.upload_part("bkt", "m.bin", *id, 1, "one part")));
}
