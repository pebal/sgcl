//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::s3::server's unfinished multipart uploads bounded (DESIGN 1248, C14):
// a bucket's at most max_uploads, an access key's at most
// max_uploads_per_key of them (the anonymous callers one client), a
// CreateMultipartUpload past either answered 503 SlowDown; an upload that
// completes, aborts or expires gives its place back; a directory's uploads
// read back at a restart count for their keys; the keys' table keeps no row
// of a key without an upload.
#include <tests/net/s3/common.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/s3/detail/store_state.h>
#include <tests/common/memory_meter.h>

#include <cstdio>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

using namespace s3_test;

namespace {
    // The rows of a bucket's table of keys, read under the store's lock
    size_t key_rows(const s3::storage& st, const std::string& bucket) {
        auto& state = *s3::detail::StorageAccess::state(st);
        std::lock_guard<std::mutex> g(state.lock);
        auto it = state.buckets.find(bucket);
        return it == state.buckets.end() ? 0 : it->second.upload_keys.size();
    }

    // A refusal of a create as S3 gives it: 503 SlowDown
    void expect_slow_down(const expected<sgcl::string, s3::error>& r, int line) {
        ASSERT_FALSE(r) << "line " << line;
        EXPECT_EQ(str(r.error().code()), "SlowDown") << "line " << line;
        EXPECT_EQ(r.error().status(), 503) << "line " << line;
    }

    void add_writer(Fixture& f) {
        f.so.keys.push_back(s3::key{"writer", "writer-secret", {{"*", s3::access::read_write}}, false});
    }
}

TEST(S3UploadShares, TheDefaults) {
    s3::server_options o;
    EXPECT_EQ(o.max_uploads, 10000u);
    EXPECT_EQ(o.max_uploads_per_key, 1000u);   // a tenth of max_uploads
}

// One key at its share is refused; another key is still served; the share
// at its boundary (the last taken, the next refused)
TEST(S3UploadShares, OneKeyAtItsShareAnotherServed) {
    Fixture f;
    add_writer(f);
    f.so.max_uploads = 20;
    f.so.max_uploads_per_key = 3;
    f.start();
    auto demo = f.client();
    auto writer = f.client("writer", "writer-secret");
    ASSERT_TRUE(demo.create_bucket("bkt"));
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(demo.create_multipart("bkt", sgcl::string("d" + std::to_string(i)))) << i;   // the third is the last taken
    }
    expect_slow_down(demo.create_multipart("bkt", "d3"), __LINE__);
    EXPECT_EQ(demo.list_multipart_uploads("bkt").value().size(), 3u);   // nothing made of the refused one
    EXPECT_TRUE(writer.create_multipart("bkt", "w0"));
    // the share is a bucket's: another bucket's uploads count apart
    ASSERT_TRUE(demo.create_bucket("other"));
    EXPECT_TRUE(demo.create_multipart("other", "d0"));
}

// The bucket's cap: past it every key is refused, whatever its share
TEST(S3UploadShares, TheBucketsCap) {
    Fixture f;
    add_writer(f);
    f.so.max_uploads = 4;
    f.so.max_uploads_per_key = 3;
    f.start();
    auto demo = f.client();
    auto writer = f.client("writer", "writer-secret");
    ASSERT_TRUE(demo.create_bucket("bkt"));
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(demo.create_multipart("bkt", "d"));
    }
    ASSERT_TRUE(writer.create_multipart("bkt", "w"));   // the fourth: the last place
    expect_slow_down(writer.create_multipart("bkt", "w"), __LINE__);
    expect_slow_down(demo.create_multipart("bkt", "d"), __LINE__);
    // a share at or past the cap leaves the cap alone to refuse
    Fixture g;
    g.so.max_uploads = 2;
    g.so.max_uploads_per_key = 5;
    g.start();
    auto c = g.client();
    ASSERT_TRUE(c.create_bucket("bkt"));
    ASSERT_TRUE(c.create_multipart("bkt", "a"));
    ASSERT_TRUE(c.create_multipart("bkt", "b"));
    expect_slow_down(c.create_multipart("bkt", "c"), __LINE__);
}

// An upload that completes, aborts or expires gives its place back
TEST(S3UploadShares, WhatIsGivenBackCountsAgain) {
    Fixture f;
    f.so.max_uploads_per_key = 2;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    auto a = s3.create_multipart("bkt", "tmp/a").value();
    auto b = s3.create_multipart("bkt", "tmp/b").value();
    expect_slow_down(s3.create_multipart("bkt", "tmp/c"), __LINE__);
    // aborted
    ASSERT_TRUE(s3.abort_multipart("bkt", "tmp/a", a));
    auto c = s3.create_multipart("bkt", "tmp/c");
    ASSERT_TRUE(c);
    expect_slow_down(s3.create_multipart("bkt", "tmp/d"), __LINE__);
    // completed
    auto e = s3.upload_part("bkt", "tmp/b", b, 1, sgcl::string("only part"));
    ASSERT_TRUE(e);
    ASSERT_TRUE(s3.complete_multipart("bkt", "tmp/b", b, {{1, *e}}));
    ASSERT_TRUE(s3.create_multipart("bkt", "tmp/d"));
    expect_slow_down(s3.create_multipart("bkt", "tmp/e"), __LINE__);
    // expired: a lifecycle's abort of zero days, due at once
    ASSERT_TRUE(f.server->set_lifecycle("bkt", {s3::lifecycle_rule{"tmp", "tmp/", {}, {}, 0}}));
    f.server->apply_lifecycle();
    EXPECT_EQ(s3.list_multipart_uploads("bkt").value().size(), 0u);
    ASSERT_TRUE(f.server->set_lifecycle("bkt", {}));
    EXPECT_TRUE(s3.create_multipart("bkt", "tmp/e"));
    EXPECT_TRUE(s3.create_multipart("bkt", "tmp/f"));
    expect_slow_down(s3.create_multipart("bkt", "tmp/g"), __LINE__);
}

// The default share at its boundary: the 1000th taken, the 1001st refused,
// another key served
TEST(S3UploadShares, TheDefaultShareAtItsBoundary) {
    Fixture f;
    add_writer(f);
    f.start();
    auto demo = f.client();
    ASSERT_TRUE(demo.create_bucket("bkt"));
    for (int i = 0; i < 1000; ++i) {
        ASSERT_TRUE(demo.create_multipart("bkt", "k")) << i;
    }
    expect_slow_down(demo.create_multipart("bkt", "k"), __LINE__);
    EXPECT_TRUE(f.client("writer", "writer-secret").create_multipart("bkt", "k"));
}

// Zero is none: the share zero leaves the bucket's cap; both zero, neither
TEST(S3UploadShares, ZeroIsNone) {
    Fixture f;
    f.so.max_uploads = 5;
    f.so.max_uploads_per_key = 0;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    for (int i = 0; i < 5; ++i) {
        ASSERT_TRUE(s3.create_multipart("bkt", "k")) << i;
    }
    expect_slow_down(s3.create_multipart("bkt", "k"), __LINE__);
    Fixture g;
    g.so.max_uploads = 0;
    g.so.max_uploads_per_key = 0;
    g.start();
    auto c = g.client();
    ASSERT_TRUE(c.create_bucket("bkt"));
    for (int i = 0; i < 1001; ++i) {
        ASSERT_TRUE(c.create_multipart("bkt", "k")) << i;
    }
    EXPECT_EQ(key_rows(*g.storage, "bkt"), 1u);   // one row a key that holds uploads, however many
}

// The anonymous callers are one client, apart from every key's
TEST(S3UploadShares, AnAnonymousCallerIsOneClient) {
    Fixture f;
    f.so.allow_anonymous = true;
    f.so.authorize = [](const s3::request_info&) { return true; };
    f.so.max_uploads_per_key = 2;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    http::client anyone = f.ts->client();
    auto start = [&] {
        return anyone.send(http::request("POST", f.url() + sgcl::string("/bkt/anon?uploads")));
    };
    for (int i = 0; i < 2; ++i) {
        auto r = start();
        ASSERT_TRUE(r);
        EXPECT_EQ(r->status(), 200) << i;
    }
    auto refused = start();
    ASSERT_TRUE(refused);
    EXPECT_EQ(refused->status(), 503);
    EXPECT_NE(str(*refused->text()).find("<Code>SlowDown</Code>"), std::string::npos);
    EXPECT_TRUE(s3.create_multipart("bkt", "signed"));   // a key's share apart
}

// A directory's uploads read back at a restart count for the keys that
// began them
TEST(S3UploadShares, ARestartCountsTheUploadsOnDisk) {
    auto dir = temp_dir("upload-shares");
    const sgcl::string root(dir.string());
    sgcl::string first;
    {
        Fixture f;
        f.so.max_uploads_per_key = 2;
        f.start(s3::storage::directory(root).value());
        auto s3 = f.client();
        ASSERT_TRUE(s3.create_bucket("bkt"));
        first = s3.create_multipart("bkt", "a").value();
        ASSERT_TRUE(s3.create_multipart("bkt", "b"));
    }
    {
        Fixture f;
        f.so.max_uploads_per_key = 2;
        f.start(s3::storage::directory(root).value());
        auto s3 = f.client();
        expect_slow_down(s3.create_multipart("bkt", "c"), __LINE__);
        ASSERT_TRUE(s3.abort_multipart("bkt", "a", first));
        EXPECT_TRUE(s3.create_multipart("bkt", "c"));
    }
    std::filesystem::remove_all(dir);
}

// The keys' table holds a row only while its key has an upload: keys that
// came and went leave none (RULES §14 point 20)
TEST(S3UploadShares, TheTableDoesNotGrowWithKeysThatLeft) {
    Fixture f;
    for (int k = 0; k < 50; ++k) {
        const std::string secret = "secret" + std::to_string(k);
        f.so.keys.push_back(s3::key{sgcl::string("k" + std::to_string(k)), crypto::secret_text(std::string_view(secret)), {{"*", s3::access::read_write}}, false});
    }
    f.start();
    ASSERT_TRUE(f.client().create_bucket("bkt"));
    for (int round = 0; round < 2; ++round) {
        for (int k = 0; k < 50; ++k) {
            const std::string name = "k" + std::to_string(k), secret = "secret" + std::to_string(k);
            auto c = f.client(name.c_str(), secret.c_str());
            auto id = c.create_multipart("bkt", "x");
            ASSERT_TRUE(id) << name;
            EXPECT_EQ(key_rows(*f.storage, "bkt"), 1u);
            ASSERT_TRUE(c.abort_multipart("bkt", "x", *id));
            EXPECT_EQ(key_rows(*f.storage, "bkt"), 0u);
        }
    }
}

namespace {
    namespace s3d = sgcl::net::s3::detail;

    // n uploads made before they enter their bucket's index, each its id
    // and its access key (of 20 characters, as AWS's: inside its
    // std::string), the i-th key of n, or one key for all
    struct Uploads {
        s3d::BucketPlain b;
        std::vector<s3d::UploadPlain> ups;

        Uploads(size_t n, bool keys) {
            ups.resize(n);
            for (size_t i = 0; i < n; ++i) {
                char id[24], key[24];
                std::snprintf(id, sizeof id, "u%019zu", i);
                std::snprintf(key, sizeof key, "AK%018zu", keys ? i : 0);
                ups[i].id = id;
                ups[i].proto.access_key = key;
            }
        }
    };

    // The unmanaged bytes of n uploads entered (and left, with leave), at n
    // and 4n, by n keys or by one
    memory_linearity::Result entered(bool keys, bool leave, double peak, double allocated) {
        return memory_linearity::measure(
            [keys](size_t n) { return Uploads(n, keys); },
            [leave](Uploads& in) {
                for (auto& u : in.ups) {
                    const std::string id = u.id;
                    s3d::upload_enter(in.b, std::move(u));
                    if (leave) {
                        s3d::upload_leave(in.b, in.b.uploads.find(id));
                    }
                }
                return in.b.upload_keys.size() + in.b.uploads.size();
            },
            memory_linearity::Options{.peak_per_unit = peak, .allocated_per_unit = allocated, .which = memory_linearity::memory::unmanaged});
    }

    // An upload's node in its bucket's index (libc++'s std::map: links and
    // colour, 32 B, the id's std::string, 24 B, and the upload), as malloc
    // gives the block (16 B steps)
    constexpr size_t UploadNode = (32 + sizeof(std::string) + sizeof(s3d::UploadPlain) + 15) / 16 * 16;
}

// What a key's row costs (RULES §7 "Memory per unit", review D1): n uploads
// entered by n access keys against n uploads of one key, in the same run;
// the difference a unit is a row of the keys' table: libc++'s std::map node
// of its links and colour (32 B), the key's std::string (24 B; an access key
// of 20 characters fits inside it) and the count (8 B), 64 B, a malloc block
// of 64. A key longer than 22 characters adds its characters' block. Each
// side within its upload's node (UploadNode) and, with a key each, its row;
// the difference within the row and 16 B of slack, and above zero. The ids
// fit inside their strings: nothing else is allocated
TEST(S3UploadShares, AKeysRowMemory) {
    const auto one = entered(false, false, UploadNode + 16, UploadNode + 16);
    const auto each = entered(true, false, UploadNode + 64 + 16, UploadNode + 64 + 16);
    if (one.skipped) {
        GTEST_SKIP() << one.reason;
    }
    EXPECT_TRUE(one.ok) << one.describe();
    EXPECT_TRUE(each.ok) << each.describe();
    if (each.bounds_checked) {
        EXPECT_GT(each.peak_per_unit - one.peak_per_unit, 0.0);
        EXPECT_LE(each.peak_per_unit - one.peak_per_unit, 64.0 + 16) << one.describe() << each.describe();
    }
}

// Keys that came and went leave nothing (RULES §14 point 20): n uploads of
// n keys each entered and left in turn, and the peak does not grow with n
// (a row and an upload at a time), the tables empty at the end
TEST(S3UploadShares, KeysThatLeftLeaveNoRow) {
    const auto r = entered(true, true, 1, UploadNode + 64 + 16);
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}
