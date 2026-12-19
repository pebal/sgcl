//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The store's lock of the S3 server (StoreState::lock) is taken by
// ~CompletingClaim, which the sweep runs for an abandoned complete (DESIGN
// 675), so nothing under it makes a managed object (RULES 3.8, DESIGN 1233):
// an allocation at the memory ceiling waits for a collection whose sweep
// waits for the lock. Its sections made errors, answers, JSON, strings of
// the bucket list, a blob's node, a listing's continuation token, paths of
// files to remove and the program's own authorize hook's request under it.
// Each kind of section is run here, in memory and on a directory, every
// refusal among them; the check of a build with assertions
// (src/async/sweep_lock.h) records the sections that allocated. A build
// without it records nothing, and the cases check the answers alone there.
#include <tests/net/s3/common.h>
#include <tests/common/sweep_lock_record.h>
#include <sgcl/net/s3.h>
#include <src/net/s3/detail/store.h>

#include <atomic>
#include <string>

using namespace s3_test;

namespace {
    constexpr const char* Lock = "s3's store lock";

    void every_section(Fixture& f) {
        auto s3 = f.client();
        // buckets: made, made again, listed, a missing one
        ASSERT_TRUE(s3.create_bucket("bkt"));
        EXPECT_EQ(str(s3.create_bucket("bkt").error().code()), "BucketAlreadyOwnedByYou");
        ASSERT_TRUE(s3.create_bucket("other"));
        ASSERT_TRUE(s3.buckets());
        EXPECT_EQ(f.storage->buckets().size(), 2u);
        EXPECT_EQ(str(s3.list("missing").error().code()), "NoSuchBucket");
        EXPECT_EQ(str(s3.put("missing", "k", "x").error().code()), "NoSuchBucket");
        EXPECT_TRUE(s3.bucket_exists("bkt").value());
        // objects: written, read, a missing key, a version that is none
        for (int i = 0; i < 6; ++i) {
            ASSERT_TRUE(s3.put("bkt", sgcl::string("dir/" + std::to_string(i)), "x"));
        }
        ASSERT_TRUE(s3.put("bkt", "top", "hello"));
        ASSERT_TRUE(s3.put("bkt", "top", "hello again"));   // a version replaced: its blob let go of
        EXPECT_EQ(str(*s3.get("bkt", "top")->bytes()), "hello again");
        EXPECT_EQ(str(s3.get("bkt", "none").error().code()), "NoSuchKey");
        EXPECT_EQ(str(s3.get("bkt", "top", {.version_id = "nope"}).error().code()), "NoSuchVersion");
        EXPECT_TRUE(s3.head("bkt", "top"));
        // listings: pages of one key (a continuation token each), versions, delimited
        auto paged = s3.list("bkt", {.max_keys = 1});
        ASSERT_TRUE(paged);
        EXPECT_EQ(paged->objects.size(), 7u);
        auto grouped = s3.list("bkt", {.delimiter = "/"});
        ASSERT_TRUE(grouped);
        EXPECT_EQ(grouped->prefixes.size(), 1u);
        EXPECT_TRUE(s3.list_versions("bkt", {.max_keys = 2}));
        // copies, one of a missing source
        EXPECT_TRUE(s3.copy("bkt", "top", "other", "copied"));
        EXPECT_EQ(str(s3.copy("bkt", "none", "other", "x").error().code()), "NoSuchKey");
        // configuration: versioning and lifecycle, read and written
        ASSERT_TRUE(s3.set_versioning("other", true));
        ASSERT_TRUE(s3.put("other", "v", "1"));
        ASSERT_TRUE(s3.put("other", "v", "2"));
        vector<s3::lifecycle_rule> rules;
        s3::lifecycle_rule rule;
        rule.id = "old";
        rule.prefix = "dir/";
        rule.expire_days = 30;
        rules.push_back(rule);
        ASSERT_TRUE(s3.set_lifecycle("bkt", rules));
        EXPECT_EQ(s3.lifecycle("bkt")->size(), 1u);
        ASSERT_TRUE(f.server->set_lifecycle("bkt", rules));
        // multipart: made, a part, its listing, completed; one aborted; refusals
        auto id = s3.create_multipart("bkt", "m.bin").value();
        auto e1 = s3.upload_part("bkt", "m.bin", id, 1, sgcl::string("part one")).value();
        ASSERT_TRUE(s3.upload_part("bkt", "m.bin", id, 1, sgcl::string("part one")));   // a part replaced: its blob let go of
        EXPECT_EQ(s3.list_parts("bkt", "m.bin", id)->size(), 1u);
        EXPECT_EQ(s3.list_multipart_uploads("bkt")->size(), 1u);
        auto done = s3.complete_multipart("bkt", "m.bin", id, {{1, s3.list_parts("bkt", "m.bin", id)->at(0).etag}});
        EXPECT_TRUE(done) << str(done.error().message());
        (void)e1;
        EXPECT_EQ(str(s3.list_parts("bkt", "m.bin", id).error().code()), "NoSuchUpload");
        EXPECT_EQ(str(s3.upload_part("bkt", "m.bin", id, 1, sgcl::string("x")).error().code()), "NoSuchUpload");
        EXPECT_EQ(str(s3.complete_multipart("bkt", "m.bin", id, {{1, "x"}}).error().code()), "NoSuchUpload");
        auto gone = s3.create_multipart("bkt", "g.bin").value();
        ASSERT_TRUE(s3.upload_part("bkt", "g.bin", gone, 1, sgcl::string("x")));
        ASSERT_TRUE(s3.abort_multipart("bkt", "g.bin", gone));
        EXPECT_EQ(str(s3.abort_multipart("bkt", "g.bin", gone).error().code()), "NoSuchUpload");
        // removals: one, several, a bucket not empty, an empty one
        ASSERT_TRUE(s3.remove("bkt", "top"));
        ASSERT_TRUE(s3.remove("bkt", vector<sgcl::string>{"dir/0", "dir/1"}));
        EXPECT_EQ(str(s3.remove_bucket("bkt").error().code()), "BucketNotEmpty");
        ASSERT_TRUE(s3.create_bucket("empty"));
        ASSERT_TRUE(s3.remove_bucket("empty"));
        EXPECT_EQ(str(s3.remove_bucket("empty").error().code()), "NoSuchBucket");
    }
}

TEST(S3SweepLock_Tests, NoSectionOfTheStoresLockAllocatesInMemory) {
    SweepLockRecord record;
    {
        Fixture f;
        f.start();
        every_section(f);
    }
    EXPECT_EQ(record.count(Lock), 0u) << "sections that allocated:\n" << record.where(Lock);
}

TEST(S3SweepLock_Tests, NoSectionOfTheStoresLockAllocatesOnADirectory) {
    sgcl_test::TempDir dir("sgcl-s3-sweep-lock");
    SweepLockRecord record;
    {
        Fixture f;
        auto st = s3::storage::directory(sgcl::string(dir.str()));
        ASSERT_TRUE(st) << str(st.error().message());
        f.start(*st);
        every_section(f);
    }
    EXPECT_EQ(record.count(Lock), 0u) << "sections that allocated:\n" << record.where(Lock);
}
