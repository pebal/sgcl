//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::s3: the client against the module's server end to end, over the
// loopback: buckets, objects whole, by range and under conditions, keys of
// every kind of character, metadata and types, streams (aws-chunked over
// HTTP, unsigned over HTTPS), multipart uploads by themselves and by hand,
// copies, listings with prefixes, delimiters and pages, removals one and
// many, versions and delete markers, presigned URLs, the errors S3 names;
// a client written apart in Python (urllib, its own SigV4) against the
// server; the client's retries against a server of the test's that fails.
#include <tests/net/capped_starts.h>
#include <tests/net/s3/common.h>
#include <tests/common/small_stack.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/s3/client_state.h>
#include <tests/common/memory_meter.h>
#include <tests/net/slow_relay.h>

#include <atomic>
#include <chrono>
#include <set>
#include <sys/stat.h>

using namespace s3_test;
using namespace std::chrono_literals;

TEST(S3, Buckets) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("photos")) << "create";
    ASSERT_TRUE(s3.async_create_bucket("videos").wait());
    EXPECT_EQ(str(s3.create_bucket("photos").error().code()), "BucketAlreadyOwnedByYou");
    EXPECT_EQ(s3.create_bucket("photos").error().status(), 409);
    for (std::string bad : {std::string("ab"), std::string("No_Upper"), std::string("-dash"), std::string("dot."), std::string("a..b"),
                            std::string("192.168.1.1"), std::string(64, 'a')}) {
        auto e = s3.create_bucket(sgcl::string(bad));
        ASSERT_FALSE(e) << bad;
        EXPECT_EQ(str(e.error().code()), "InvalidBucketName") << bad;
        EXPECT_EQ(e.error().status(), 0) << bad;
    }
    auto all = s3.buckets();
    ASSERT_TRUE(all);
    ASSERT_EQ(all->size(), 2u);
    EXPECT_EQ(str((*all)[0]), "photos");
    EXPECT_TRUE(*s3.bucket_exists("photos"));
    EXPECT_FALSE(*s3.bucket_exists("nothere"));
    ASSERT_TRUE(s3.put("photos", "a.txt", "x"));
    EXPECT_EQ(str(s3.remove_bucket("photos").error().code()), "BucketNotEmpty");
    ASSERT_TRUE(s3.remove("photos", "a.txt"));
    EXPECT_TRUE(s3.remove_bucket("photos"));
    EXPECT_FALSE(*s3.bucket_exists("photos"));
    EXPECT_EQ(str(s3.remove_bucket("photos").error().code()), "NoSuchBucket");
    EXPECT_EQ(f.storage->buckets().size(), 1u);
}

TEST(S3, ObjectsWholeAndDescribed) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    s3::put_options o;
    o.metadata = {{"Owner", "alice"}, {"x", "y z"}};
    o.cache_control = "max-age=60";
    o.content_disposition = "attachment; filename=\"a.txt\"";
    auto w = s3.put("bkt", "dir/a.txt", "hello", o);
    ASSERT_TRUE(w) << str(w.error().message());
    EXPECT_EQ(str(w->etag), "5d41402abc4b2a76b9719d911017c592");
    EXPECT_EQ(w->size, 5u);
    EXPECT_TRUE(w->version_id.empty());
    auto obj = s3.get("bkt", "dir/a.txt");
    ASSERT_TRUE(obj) << str(obj.error().message());
    EXPECT_EQ(str(*obj->text()), "hello");
    auto& i = obj->info();
    EXPECT_EQ(i.size, 5u);
    EXPECT_EQ(str(i.etag), "5d41402abc4b2a76b9719d911017c592");
    EXPECT_EQ(str(i.content_type), "text/plain; charset=utf-8");
    EXPECT_EQ(str(i.cache_control), "max-age=60");
    EXPECT_EQ(str(i.content_disposition), "attachment; filename=\"a.txt\"");
    ASSERT_EQ(i.metadata.size(), 2u);
    std::set<std::string> meta;
    for (auto& [n, v] : i.metadata) {
        meta.insert(str(n) + "=" + str(v));
    }
    EXPECT_TRUE(meta.count("owner=alice"));
    EXPECT_TRUE(meta.count("x=y z"));
    EXPECT_LT(std::abs(i.last_modified.unix_seconds() - time::now().unix_seconds()), 60);
    auto h = s3.head("bkt", "dir/a.txt");
    ASSERT_TRUE(h);
    EXPECT_EQ(h->size, 5u);
    // bytes, an empty object, a type given, the default for an unknown extension
    std::string bin = bytes_of(1000);
    ASSERT_TRUE(s3.put("bkt", "bin", as_bytes(bin)));
    EXPECT_EQ(str(*s3.get("bkt", "bin")->bytes()), bin);
    EXPECT_EQ(str(s3.head("bkt", "bin")->content_type), "application/octet-stream");
    ASSERT_TRUE(s3.put("bkt", "empty", ""));
    EXPECT_EQ(s3.head("bkt", "empty")->size, 0u);
    EXPECT_EQ(str(*s3.get("bkt", "empty")->text()), "");
    ASSERT_TRUE(s3.put("bkt", "typed", "{}", {.content_type = "application/json"}));
    EXPECT_EQ(str(s3.head("bkt", "typed")->content_type), "application/json");
    // what is not there
    EXPECT_EQ(str(s3.get("bkt", "missing").error().code()), "NoSuchKey");
    EXPECT_EQ(str(s3.head("bkt", "missing").error().code()), "NoSuchKey");
    EXPECT_EQ(str(s3.get("nobucket", "x").error().code()), "NoSuchBucket");
    EXPECT_EQ(str(s3.put("nobucket", "x", "y").error().code()), "NoSuchBucket");
    // a key that cannot travel in a URL: refused before any request
    for (const char* bad : {"", "a/../b", "./x", "x/.", ".."}) {
        auto e = s3.put("bkt", bad, "x");
        ASSERT_FALSE(e) << bad;
        EXPECT_EQ(str(e.error().code()), "InvalidObjectName");
    }
    EXPECT_FALSE(s3.put("bkt", sgcl::string(std::string(1025, 'k')), "x"));
    // metadata past 2 KB
    s3::put_options big;
    big.metadata = {{"m", sgcl::string(std::string(2100, 'v'))}};
    EXPECT_EQ(str(s3.put("bkt", "meta", "x", big).error().code()), "MetadataTooLarge");
}

TEST(S3, KeysOfEveryCharacter) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    std::vector<std::string> keys = {"a b", "a+b", "a%20b", "ąż/ćź.txt", "q?x=1&y=2", "hash#frag", "semi;colon", "~tilde", "tab\there",
                                     "dots...x", "trailing/", "/leading", "many//slashes", "quote'\"", "brackets[]{}<>", "unicode/\xF0\x9F\x98\x80"};
    for (auto& k : keys) {
        auto w = s3.put("bkt", sgcl::string(k), sgcl::string("v:" + k));
        ASSERT_TRUE(w) << k << ": " << str(w.error().message());
        auto g = s3.get("bkt", sgcl::string(k));
        ASSERT_TRUE(g) << k;
        EXPECT_EQ(str(*g->text()), "v:" + k);
    }
    auto l = s3.list("bkt");
    ASSERT_TRUE(l);
    std::set<std::string> listed;
    for (auto& o : l->objects) {
        listed.insert(str(o.key));
    }
    for (auto& k : keys) {
        EXPECT_TRUE(listed.count(k)) << k;
    }
    // listed in byte order
    for (size_t i = 1; i < l->objects.size(); ++i) {
        EXPECT_LT(str(l->objects[i - 1].key), str(l->objects[i].key));
    }
}

TEST(S3, RangesAndConditions) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    std::string data = bytes_of(10000);
    auto w = s3.put("bkt", "r", as_bytes(data));
    ASSERT_TRUE(w);
    auto part = s3.get("bkt", "r", {.range = s3::byte_range{100, 199}});
    ASSERT_TRUE(part);
    EXPECT_EQ(str(*part->bytes()), data.substr(100, 100));
    EXPECT_EQ(part->info().size, 10000u);
    ASSERT_TRUE(part->content_range());
    EXPECT_EQ(part->content_range()->first, 100u);
    EXPECT_EQ(part->content_range()->second, 199u);
    auto tail = s3.get("bkt", "r", {.range = s3::byte_range{9990, {}}});
    EXPECT_EQ(str(*tail->bytes()), data.substr(9990));
    auto past_end = s3.get("bkt", "r", {.range = s3::byte_range{9995, 20000}});
    EXPECT_EQ(str(*past_end->bytes()), data.substr(9995));
    EXPECT_EQ(str(s3.get("bkt", "r", {.range = s3::byte_range{10000, {}}}).error().code()), "InvalidRange");
    EXPECT_EQ(s3.get("bkt", "r", {.range = s3::byte_range{10000, {}}}).error().status(), 416);
    // a suffix range by hand: the last 10 bytes
    {
        http::request req("GET", f.url() + sgcl::string("/bkt/r"));
        req.set_header("Range", "bytes=-10");
        net::sigv4::credentials c;
        c.access_key = "demo";
        c.secret_key = "demo-secret";
        net::sigv4::sign(req, c);
        auto res = f.ts->client().send(req);
        ASSERT_TRUE(res);
        EXPECT_EQ(res->status(), 206);
        EXPECT_EQ(str(*res->bytes()), data.substr(9990));
    }
    // conditions
    std::string etag = str(w->etag);
    EXPECT_TRUE(s3.get("bkt", "r", {.if_match = sgcl::string(etag)}));
    EXPECT_TRUE(s3.get("bkt", "r", {.if_match = sgcl::string("\"" + etag + "\"")}));
    EXPECT_EQ(str(s3.get("bkt", "r", {.if_match = "other"}).error().code()), "PreconditionFailed");
    EXPECT_EQ(s3.get("bkt", "r", {.if_none_match = sgcl::string(etag)}).error().status(), 304);
    EXPECT_EQ(s3.get("bkt", "r", {.if_none_match = "*"}).error().status(), 304);
    EXPECT_TRUE(s3.get("bkt", "r", {.if_none_match = "other"}));
    EXPECT_EQ(s3.get("bkt", "r", {.if_modified_since = time::now() + hour}).error().status(), 304);
    EXPECT_TRUE(s3.get("bkt", "r", {.if_modified_since = time::now() - hour}));
    EXPECT_EQ(str(s3.get("bkt", "r", {.if_unmodified_since = time::now() - hour}).error().code()), "PreconditionFailed");
    EXPECT_EQ(str(s3.head("bkt", "r", {.if_match = "other"}).error().code()), "PreconditionFailed");
    // conditional writes
    EXPECT_EQ(str(s3.put("bkt", "r", "new", {.if_none_match = "*"}).error().code()), "PreconditionFailed");
    EXPECT_TRUE(s3.put("bkt", "fresh", "new", {.if_none_match = "*"}));
    EXPECT_EQ(str(s3.put("bkt", "r", "new", {.if_match = "deadbeef"}).error().code()), "PreconditionFailed");
    EXPECT_TRUE(s3.put("bkt", "r", "new", {.if_match = sgcl::string(etag)}));
    EXPECT_EQ(str(*s3.get("bkt", "r")->text()), "new");
}

TEST(S3, StreamsAndParts) {
    for (bool tls : {false, true}) {
        Fixture f;
        f.tls = tls;
        f.start();
        auto s3 = f.client();
        ASSERT_TRUE(s3.create_bucket("bkt"));
        auto dir = temp_dir("streams");
        // a stream of a known length: one request (aws-chunked over http, unsigned over https)
        std::string small = bytes_of(300000, 2);
        std::string small_path = (dir / "small.bin").string();
        std::ofstream(small_path, std::ios::binary) << small;
        auto up = s3.upload("bkt", "small.bin", sgcl::string(small_path));
        ASSERT_TRUE(up) << str(up.error().message());
        EXPECT_EQ(up->size, small.size());
        EXPECT_EQ(str(*s3.get("bkt", "small.bin")->bytes()), small);
        EXPECT_EQ(str(up->etag).find('-'), std::string::npos);
        // past part_size: parts in flight, completed; its ETag of parts
        std::string big = bytes_of(13 * 1024 * 1024 + 123, 3);
        std::string big_path = (dir / "big.bin").string();
        std::ofstream(big_path, std::ios::binary) << big;
        s3::put_options o;
        o.part_size = 5 * 1024 * 1024;
        o.concurrency = 2;
        auto multi = s3.upload("bkt", "big.bin", sgcl::string(big_path), o);
        ASSERT_TRUE(multi) << str(multi.error().message());
        EXPECT_EQ(multi->size, big.size());
        EXPECT_NE(str(multi->etag).find("-3"), std::string::npos) << str(multi->etag);
        auto back = s3.get("bkt", "big.bin");
        ASSERT_TRUE(back);
        EXPECT_EQ(back->info().size, big.size());
        EXPECT_TRUE(str(*back->bytes()) == big);
        // a stream of no length: parts
        io::reader stream = io::open(sgcl::string(big_path)).value();
        auto unknown = s3.put("bkt", "unknown.bin", stream, nullopt, o);
        ASSERT_TRUE(unknown) << str(unknown.error().message());
        EXPECT_EQ(unknown->size, big.size());
        EXPECT_EQ(str(unknown->etag), str(multi->etag));
        // bytes past part_size go in parts too
        auto bytes_multi = s3.put("bkt", "bytes.bin", as_bytes(big), o);
        ASSERT_TRUE(bytes_multi);
        EXPECT_EQ(str(bytes_multi->etag), str(multi->etag));
        // a download through path + ".part"
        std::string out = (dir / "out.bin").string();
        auto n = s3.download("bkt", "big.bin", sgcl::string(out));
        ASSERT_TRUE(n) << str(n.error().message());
        EXPECT_EQ(*n, big.size());
        EXPECT_FALSE(std::filesystem::exists(out + ".part"));
        std::ifstream in(out, std::ios::binary);
        std::string got((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_TRUE(got == big);
        // a stream through the async form, the body as a stream
        auto g = s3.async_get("bkt", "small.bin").wait();
        ASSERT_TRUE(g);
        auto all = g->body().read_all();
        ASSERT_TRUE(all);
        EXPECT_EQ(all->size(), small.size());
        std::filesystem::remove_all(dir);
    }
}

TEST(S3, MultipartByHand) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    auto id = s3.create_multipart("bkt", "m.bin", {.content_type = "application/x-test", .metadata = {{"k", "v"}}});
    ASSERT_TRUE(id) << str(id.error().message());
    std::string p1 = bytes_of(5 * 1024 * 1024, 4), p2 = bytes_of(5 * 1024 * 1024, 5), p3 = "the end";
    auto e1 = s3.upload_part("bkt", "m.bin", *id, 1, as_bytes(p1));
    auto e3 = s3.upload_part("bkt", "m.bin", *id, 3, sgcl::string(p3));
    ASSERT_TRUE(e1 && e3);
    // part 2 sent twice: the second replaces the first
    ASSERT_TRUE(s3.upload_part("bkt", "m.bin", *id, 2, sgcl::string("first try")));
    auto e2 = s3.upload_part("bkt", "m.bin", *id, 2, as_bytes(p2));
    ASSERT_TRUE(e2);
    auto parts = s3.list_parts("bkt", "m.bin", *id);
    ASSERT_TRUE(parts);
    ASSERT_EQ(parts->size(), 3u);
    EXPECT_EQ((*parts)[1].number, 2);
    EXPECT_EQ((*parts)[1].size, p2.size());
    EXPECT_EQ(str((*parts)[1].etag), str(*e2));
    auto uploads = s3.list_multipart_uploads("bkt");
    ASSERT_TRUE(uploads);
    ASSERT_EQ(uploads->size(), 1u);
    EXPECT_EQ(str((*uploads)[0].upload_id), str(*id));
    // the refusals of a completion
    EXPECT_EQ(str(s3.complete_multipart("bkt", "m.bin", *id, {{2, *e2}, {1, *e1}}).error().code()), "InvalidPartOrder");
    EXPECT_EQ(str(s3.complete_multipart("bkt", "m.bin", *id, {{1, *e1}, {2, "bogus"}}).error().code()), "InvalidPart");
    EXPECT_EQ(str(s3.complete_multipart("bkt", "m.bin", *id, {{1, *e1}, {4, *e1}}).error().code()), "InvalidPart");
    EXPECT_EQ(str(s3.complete_multipart("bkt", "m.bin", *id, {{3, *e3}, {4, *e3}}).error().code()), "InvalidPart");
    auto done = s3.complete_multipart("bkt", "m.bin", *id, {{1, *e1}, {2, *e2}, {3, *e3}});
    ASSERT_TRUE(done) << str(done.error().message());
    EXPECT_NE(str(done->etag).find("-3"), std::string::npos);
    auto obj = s3.get("bkt", "m.bin");
    ASSERT_TRUE(obj);
    EXPECT_EQ(str(obj->info().content_type), "application/x-test");
    EXPECT_TRUE(str(*obj->bytes()) == p1 + p2 + p3);
    EXPECT_EQ(s3.list_multipart_uploads("bkt")->size(), 0u);
    EXPECT_EQ(str(s3.list_parts("bkt", "m.bin", *id).error().code()), "NoSuchUpload");
    // a part under 5 MB not the last: EntityTooSmall
    auto small = s3.create_multipart("bkt", "s.bin").value();
    auto s1 = s3.upload_part("bkt", "s.bin", small, 1, sgcl::string("tiny")).value();
    auto s2 = s3.upload_part("bkt", "s.bin", small, 2, sgcl::string("tiny")).value();
    EXPECT_EQ(str(s3.complete_multipart("bkt", "s.bin", small, {{1, s1}, {2, s2}}).error().code()), "EntityTooSmall");
    // aborted
    ASSERT_TRUE(s3.abort_multipart("bkt", "s.bin", small));
    EXPECT_EQ(str(s3.abort_multipart("bkt", "s.bin", small).error().code()), "NoSuchUpload");
    EXPECT_EQ(str(s3.upload_part("bkt", "s.bin", small, 1, sgcl::string("x")).error().code()), "NoSuchUpload");
    // part numbers out of 1..10000
    auto range = s3.create_multipart("bkt", "r.bin").value();
    EXPECT_EQ(str(s3.upload_part("bkt", "r.bin", range, 0, sgcl::string("x")).error().code()), "InvalidArgument");
    EXPECT_EQ(str(s3.upload_part("bkt", "r.bin", range, 10001, sgcl::string("x")).error().code()), "InvalidArgument");
}

TEST(S3, CopiesAndListings) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("src"));
    ASSERT_TRUE(s3.create_bucket("bkt"));
    ASSERT_TRUE(s3.put("src", "src.txt", "hello", {.metadata = {{"k", "v"}}}));
    auto c = s3.copy("src", "src.txt", "bkt", "dst.txt");
    ASSERT_TRUE(c) << str(c.error().message());
    EXPECT_EQ(str(c->etag), "5d41402abc4b2a76b9719d911017c592");
    auto copied = s3.head("bkt", "dst.txt").value();
    ASSERT_EQ(copied.metadata.size(), 1u);
    EXPECT_EQ(str(copied.metadata[0].second), "v");
    // metadata replaced
    auto r = s3.copy("src", "src.txt", "bkt", "replaced.txt", {.content_type = "text/x-other", .metadata = {{"n", "w"}}});
    ASSERT_TRUE(r);
    auto replaced = s3.head("bkt", "replaced.txt").value();
    EXPECT_EQ(str(replaced.content_type), "text/x-other");
    ASSERT_EQ(replaced.metadata.size(), 1u);
    EXPECT_EQ(str(replaced.metadata[0].first), "n");
    EXPECT_EQ(str(s3.copy("src", "missing", "bkt", "x").error().code()), "NoSuchKey");
    // a copy onto itself without a change: refused; with new metadata: taken
    EXPECT_FALSE(s3.copy("src", "src.txt", "src", "src.txt"));
    EXPECT_TRUE(s3.copy("src", "src.txt", "src", "src.txt", {.metadata = {{"k", "v2"}}}));
    // listings
    for (int i = 0; i < 25; ++i) {
        ASSERT_TRUE(s3.put("bkt", sgcl::string("logs/2026/" + std::to_string(100 + i)), "x"));
    }
    ASSERT_TRUE(s3.put("bkt", "logs/2025/old", "x"));
    ASSERT_TRUE(s3.put("bkt", "logs/readme", "x"));
    auto all = s3.list("bkt", {.prefix = "logs/"});
    ASSERT_TRUE(all);
    EXPECT_EQ(all->objects.size(), 27u);
    EXPECT_FALSE(all->truncated);
    auto grouped = s3.list("bkt", {.prefix = "logs/", .delimiter = "/"});
    ASSERT_TRUE(grouped);
    ASSERT_EQ(grouped->prefixes.size(), 2u);
    EXPECT_EQ(str(grouped->prefixes[0]), "logs/2025/");
    EXPECT_EQ(str(grouped->prefixes[1]), "logs/2026/");
    ASSERT_EQ(grouped->objects.size(), 1u);
    EXPECT_EQ(str(grouped->objects[0].key), "logs/readme");
    // pages of 10
    auto page = s3.list("bkt", {.prefix = "logs/2026/", .max_keys = 10, .all_pages = false}).value();
    EXPECT_EQ(page.objects.size(), 10u);
    EXPECT_TRUE(page.truncated);
    std::set<std::string> seen;
    for (auto& o : page.objects) {
        seen.insert(str(o.key));
    }
    while (page.truncated) {
        page = s3.list("bkt", {.prefix = "logs/2026/", .token = page.next_token, .max_keys = 10, .all_pages = false}).value();
        for (auto& o : page.objects) {
            EXPECT_TRUE(seen.insert(str(o.key)).second) << str(o.key);
        }
    }
    EXPECT_EQ(seen.size(), 25u);
    // every page joined by itself, pages of 7
    EXPECT_EQ(s3.list("bkt", {.prefix = "logs/2026/", .max_keys = 7}).value().objects.size(), 25u);
    // start-after
    auto after = s3.list("bkt", {.prefix = "logs/2026/", .start_after = "logs/2026/120"}).value();
    EXPECT_EQ(after.objects.size(), 4u);
    // removals of many
    vector<sgcl::string> keys;
    for (auto& o : all->objects) {
        keys.push_back(o.key);
    }
    keys.push_back("not/there");
    auto removed = s3.remove("bkt", keys);
    ASSERT_TRUE(removed);
    EXPECT_TRUE(removed->empty());
    EXPECT_EQ(s3.list("bkt", {.prefix = "logs/"}).value().objects.size(), 0u);
    // the removal of what is not there is no error
    EXPECT_TRUE(s3.remove("bkt", "nothing"));
}

TEST(S3, Versions) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("ver"));
    ASSERT_TRUE(s3.set_versioning("ver", true));
    auto v1 = s3.put("ver", "k", "one").value();
    auto v2 = s3.put("ver", "k", "two").value();
    EXPECT_FALSE(v1.version_id.empty());
    EXPECT_NE(str(v1.version_id), str(v2.version_id));
    EXPECT_EQ(str(*s3.get("ver", "k")->text()), "two");
    EXPECT_EQ(str(*s3.get("ver", "k", {.version_id = v1.version_id})->text()), "one");
    EXPECT_EQ(str(s3.get("ver", "k")->info().version_id), str(v2.version_id));
    // a removal is a delete marker; the versions stay
    ASSERT_TRUE(s3.remove("ver", "k"));
    EXPECT_EQ(str(s3.get("ver", "k").error().code()), "NoSuchKey");
    EXPECT_EQ(str(*s3.get("ver", "k", {.version_id = v1.version_id})->text()), "one");
    auto versions = s3.list_versions("ver").value();
    ASSERT_EQ(versions.objects.size(), 3u);
    EXPECT_TRUE(versions.objects[0].delete_marker);
    EXPECT_TRUE(versions.objects[0].is_latest);
    EXPECT_FALSE(versions.objects[1].is_latest);
    EXPECT_EQ(str(versions.objects[2].version_id), str(v1.version_id));
    EXPECT_EQ(s3.list("ver").value().objects.size(), 0u);
    // the marker removed: the newest version is current again
    ASSERT_TRUE(s3.remove("ver", "k", versions.objects[0].version_id));
    EXPECT_EQ(str(*s3.get("ver", "k")->text()), "two");
    // a version removed for good
    ASSERT_TRUE(s3.remove("ver", "k", v2.version_id));
    EXPECT_EQ(str(*s3.get("ver", "k")->text()), "one");
    EXPECT_EQ(str(s3.get("ver", "k", {.version_id = "nope"}).error().code()), "NoSuchVersion");
    // suspended: new writes replace the null version, the old versions stay
    ASSERT_TRUE(s3.set_versioning("ver", false));
    auto n1 = s3.put("ver", "k", "null one").value();
    auto n2 = s3.put("ver", "k", "null two").value();
    EXPECT_TRUE(n1.version_id.empty());
    EXPECT_TRUE(n2.version_id.empty());
    auto after = s3.list_versions("ver", {.prefix = "k"}).value();
    ASSERT_EQ(after.objects.size(), 2u);
    EXPECT_TRUE(after.objects[0].version_id.empty());
    EXPECT_EQ(str(*s3.get("ver", "k")->text()), "null two");
    // pages of versions
    ASSERT_TRUE(s3.set_versioning("ver", true));
    for (int i = 0; i < 5; ++i) {
        ASSERT_TRUE(s3.put("ver", "p", sgcl::string(std::to_string(i))));
    }
    auto first = s3.list_versions("ver", {.prefix = "p", .max_keys = 2, .all_pages = false}).value();
    EXPECT_EQ(first.objects.size(), 2u);
    EXPECT_TRUE(first.truncated);
    EXPECT_EQ(s3.list_versions("ver", {.prefix = "p", .max_keys = 2}).value().objects.size(), 5u);
}

TEST(S3, PresignedUrls) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    ASSERT_TRUE(s3.put("bkt", "a b.txt", "hello"));
    http::client anyone = f.ts->client();
    auto got = anyone.get(s3.presign_get("bkt", "a b.txt").value());
    ASSERT_TRUE(got);
    EXPECT_EQ(got->status(), 200);
    EXPECT_EQ(str(*got->text()), "hello");
    auto put = anyone.send(http::request("PUT", s3.presign_put("bkt", "up.txt").value()).set_body(sgcl::string("uploaded")));
    ASSERT_TRUE(put);
    EXPECT_EQ(put->status(), 200);
    EXPECT_EQ(str(*s3.get("bkt", "up.txt")->text()), "uploaded");
    // expired: made two hours ago for an hour
    net::sigv4::credentials c;
    c.access_key = "demo";
    c.secret_key = "demo-secret";
    net::sigv4::options o;
    o.time = time::now() - 2 * hour;
    auto old = net::sigv4::presign("GET", f.url() + sgcl::string("/bkt/a%20b.txt"), c, hour, o);
    auto expired = anyone.get(old);
    ASSERT_TRUE(expired);
    EXPECT_EQ(expired->status(), 403);
    EXPECT_NE(str(*expired->text()).find("AccessDenied"), std::string::npos);
    // another key's secret
    c.secret_key = "wrong";
    auto forged = anyone.get(net::sigv4::presign("GET", f.url() + sgcl::string("/bkt/a%20b.txt"), c, hour));
    EXPECT_EQ(forged->status(), 403);
    EXPECT_NE(str(*forged->text()).find("SignatureDoesNotMatch"), std::string::npos);
}

TEST(S3, ErrorsAndUnsupported) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    http::client raw = f.ts->client();
    net::sigv4::credentials c;
    c.access_key = "demo";
    c.secret_key = "demo-secret";
    auto signed_send = [&](const char* method, const std::string& path) {
        http::request req(method, f.url() + sgcl::string(path));
        net::sigv4::sign(req, c);
        return raw.send(req).value();
    };
    for (const char* sub : {"/bkt?acl", "/bkt?policy", "/bkt?cors", "/bkt/k?tagging", "/bkt?encryption"}) {
        auto r = signed_send("GET", sub);
        EXPECT_EQ(r.status(), 501) << sub;
        EXPECT_NE(str(*r.text()).find("<Code>NotImplemented</Code>"), std::string::npos) << sub;
    }
    auto unsigned_ = raw.get(f.url() + sgcl::string("/bkt/k"));
    ASSERT_TRUE(unsigned_);
    EXPECT_EQ(unsigned_->status(), 403);
    std::string body = str(*unsigned_->text());
    EXPECT_NE(body.find("<Code>AccessDenied</Code>"), std::string::npos);
    EXPECT_NE(body.find("<RequestId>"), std::string::npos);
    EXPECT_FALSE(unsigned_->header("x-amz-request-id").empty());
    EXPECT_EQ(signed_send("PATCH", "/bkt/k").status(), 405);
    EXPECT_EQ(signed_send("POST", "/").status(), 405);
    // the location
    auto loc = signed_send("GET", "/bkt?location");
    EXPECT_EQ(loc.status(), 200);
    EXPECT_NE(str(*loc.text()).find("LocationConstraint"), std::string::npos);
    // ListObjects v1 with a marker
    ASSERT_TRUE(s3.put("bkt", "k1", "x"));
    ASSERT_TRUE(s3.put("bkt", "k2", "x"));
    auto v1 = signed_send("GET", "/bkt?marker=k1");
    std::string v1body = str(*v1.text());
    EXPECT_NE(v1body.find("<Key>k2</Key>"), std::string::npos);
    EXPECT_EQ(v1body.find("<Key>k1</Key>"), std::string::npos);
    // the error type's own boundaries
    s3::error none;
    EXPECT_TRUE(none.code().empty());
    EXPECT_EQ(none.status(), 0);
    s3::error t(io::error(std::make_error_code(std::errc::connection_refused), "dial", "x"));
    EXPECT_TRUE(t.transport());
    EXPECT_TRUE(t.code().empty());
    EXPECT_FALSE(t == none);
    EXPECT_EQ(s3::error("A", "b", 1), s3::error("A", "b", 1));
}

// A client written apart: Python's urllib with its own SigV4
TEST(S3, PythonClientAgainstTheServer) {
    if (!test_helpers::have_tool("python3")) {
        GTEST_SKIP() << "no python3";
    }
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("pyb"));
    std::string script = (source_root() / "tests/net/s3/python/sigv4.py").string();
    std::string out = run("python3 -I " + script + " put " + str(f.url()) + " pyb 'dir/a b.txt' 'from python' demo demo-secret us-east-1 2>&1");
    EXPECT_EQ(out, "from python\n");
    EXPECT_EQ(str(*s3.get("pyb", "dir/a b.txt")->text()), "from python");
}

// Every attempt sends the body the call holds (module review D3, DESIGN
// 1007): a put of 4 MiB answered 503 twice, then taken. The old code copied
// the body at the call, then into each attempt's request (set_body of a
// vector) and into what each send keeps (the request's vector copied); the
// fixed one sends the task's slice as it is. The server reads each body to
// its end before it answers, as S3 does (one answering a body it has not
// read closes the connection under the client's write: a broken pipe on
// every attempt, each retried until the retries are spent), by a task
// through one block of 64 KiB. Managed bytes of every
// thread, counted in builds with assertions (the server's side included:
// its block a request): under twice the body, the figure printed
TEST(S3, ARetrySendsTheBodyItHoldsNoCopy) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed allocations are counted in builds with assertions";
    }
    constexpr size_t Body = size_t(4) << 20;
    sgcl::tracked_ptr<std::atomic<int>> hits = sgcl::make_tracked<std::atomic<int>>(0);
    http::test_server flaky([hits](http::request r, http::response_writer w) -> async::task<> {
        sgcl::vector<std::byte> room(64 << 10);   // an async read keeps its buffer: a managed one
        const io::reader in = r.body();
        for (;;) {
            auto n = co_await in.async_read(room.as_slice());
            if (!n || *n == 0) {
                break;
            }
        }
        if (hits->fetch_add(1) < 2) {
            w.set_status(503);
            w.set_header("Content-Type", "application/xml");
            w.write("<Error><Code>SlowDown</Code><Message>Please reduce your request rate.</Message></Error>");
            co_return;
        }
        w.set_header("ETag", "\"abc\"");
        w.write("ok");
    });
    s3::options o;
    o.credentials.access_key = "k";
    o.credentials.secret_key = "s";
    o.retries = 3;
    s3::client c(flaky.url(), o);
    vector<byte> body(Body, byte('b'));
    const slice<const byte> held(body);
    memory_meter m(memory_meter::process_wide);
    auto got = c.async_put("bkt", "k", held).wait();
    m.stop();
    ASSERT_TRUE(got) << str(got.error().message());
    EXPECT_EQ(hits->load(), 3);
    const size_t allocated = m.managed().allocated_bytes;
    std::printf("retried put of %zu B: %zu B managed allocated in all\n", Body, allocated);
    EXPECT_LT(allocated, 2 * Body);
}

// The client's retries: a server of the test's that answers 503 SlowDown twice
TEST(S3, RetriesWhatMayPass) {
    sgcl::tracked_ptr<std::atomic<int>> hits = sgcl::make_tracked<std::atomic<int>>(0);
    http::test_server flaky([hits](http::request, http::response_writer w) {
        if (hits->fetch_add(1) < 2) {
            w.set_status(503);
            w.set_header("Content-Type", "application/xml");
            w.write("<Error><Code>SlowDown</Code><Message>Please reduce your request rate.</Message></Error>");
            return;
        }
        w.set_header("ETag", "\"abc\"");
        w.write("ok");
    });
    s3::options o;
    o.credentials.access_key = "k";
    o.credentials.secret_key = "s";
    o.retries = 3;
    s3::client c(flaky.url(), o);
    auto got = c.get("bkt", "k");
    ASSERT_TRUE(got) << str(got.error().message());
    EXPECT_EQ(hits->load(), 3);
    // no retries: the first refusal is the error
    hits->store(0);
    o.retries = 0;
    s3::client once(flaky.url(), o);
    auto e = once.get("bkt", "k");
    ASSERT_FALSE(e);
    EXPECT_EQ(str(e.error().code()), "SlowDown");
    EXPECT_EQ(e.error().status(), 503);
    // a transport failure
    s3::client nowhere("http://127.0.0.1:1", o);
    auto t = nowhere.get("bkt", "k");
    ASSERT_FALSE(t);
    EXPECT_TRUE(t.error().transport());
    EXPECT_THROW(s3::client("ftp://x"), std::invalid_argument);
}

TEST(S3, ClientAddressing) {
    // virtual-hosted for a name, path style for a port or an address, as set
    s3::options o;
    o.credentials.access_key = "k";
    o.credentials.secret_key = "s";
    EXPECT_EQ(str(s3::client("https://s3.example.com", o).presign_get("bkt", "k").value()).rfind("https://bkt.s3.example.com/k?", 0), 0u);
    EXPECT_EQ(str(s3::client("http://127.0.0.1:9000", o).presign_get("bkt", "k").value()).rfind("http://127.0.0.1:9000/bkt/k?", 0), 0u);
    EXPECT_EQ(str(s3::client("https://minio.example.com:9000/base/", o).presign_get("bkt", "k").value()).rfind("https://minio.example.com:9000/base/bkt/k?", 0), 0u);
    o.path_style = true;
    EXPECT_EQ(str(s3::client("https://s3.example.com", o).presign_get("bkt", "a b").value()).rfind("https://s3.example.com/bkt/a%20b?", 0), 0u);
    s3::client a("https://s3.example.com", o);
    s3::client b = a;
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a == s3::client("https://s3.example.com", o));
}

// The audit's findings (DESIGN 540, net-mail-cloud 2, 3, 17): each case below
// was taken by the module before the repair

// net-mail-cloud 2: a field x-amz-* outside the signature changes nothing. A
// presigned PUT given x-amz-copy-source does not become a copy of another
// bucket's object: 403, the destination not written
TEST(S3Audit, PresignedPutCannotBecomeACopy) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("uploads"));
    ASSERT_TRUE(s3.create_bucket("private"));
    ASSERT_TRUE(s3.put("private", "payroll.csv", "secret salaries"));
    http::client anyone = f.ts->client();
    const sgcl::string url = s3.presign_put("uploads", "u/123").value();
    auto refused = [&](const char* field, const char* value) {
        http::request req("PUT", url);
        req.set_header(sgcl::string(field), sgcl::string(value));
        req.set_body(sgcl::string("x"));
        auto r = anyone.send(req);
        ASSERT_TRUE(r) << field;
        EXPECT_EQ(r->status(), 403) << field;
        std::string body = str(*r->text());
        EXPECT_NE(body.find("<Code>AccessDenied</Code>"), std::string::npos) << field << ": " << body;
        EXPECT_NE(body.find("not signed"), std::string::npos) << field << ": " << body;
    };
    refused("x-amz-copy-source", "/private/payroll.csv");
    refused("X-Amz-Copy-Source", "/private/payroll.csv");
    refused("x-amz-metadata-directive", "REPLACE");
    refused("x-amz-meta-owner", "mallory");
    refused("x-amz-server-side-encryption", "AES256");
    refused("x-amz-checksum-crc32", "AAAAAA==");
    EXPECT_FALSE(s3.head("uploads", "u/123"));
    // a presigned GET given x-amz-* fields: refused as well
    http::request get("GET", s3.presign_get("private", "payroll.csv").value());
    get.set_header("x-amz-checksum-mode", "ENABLED");
    auto g = anyone.send(get);
    ASSERT_TRUE(g);
    EXPECT_EQ(g->status(), 403);
    // X-Amz-Content-Sha256 unsigned on a presigned request: taken, as AWS takes it
    http::request plain("PUT", url);
    plain.set_header("x-amz-content-sha256", "UNSIGNED-PAYLOAD");
    plain.set_body(sgcl::string("uploaded"));
    auto p = anyone.send(plain);
    ASSERT_TRUE(p);
    EXPECT_EQ(p->status(), 200) << str(*p->text());
    EXPECT_EQ(str(*s3.get("uploads", "u/123")->text()), "uploaded");
    // signed by its Authorization: a field x-amz-* added after the signing
    net::sigv4::credentials c;
    c.access_key = "demo";
    c.secret_key = "demo-secret";
    http::request late("PUT", f.url() + sgcl::string("/uploads/u/124"));
    late.set_body(sgcl::string("y"));
    net::sigv4::sign(late, c);
    late.set_header("x-amz-copy-source", "/private/payroll.csv");
    auto l = anyone.send(late);
    ASSERT_TRUE(l);
    EXPECT_EQ(l->status(), 403);
    EXPECT_FALSE(s3.head("uploads", "u/124"));
    // signed with the field: the copy the key may make
    http::request copy("PUT", f.url() + sgcl::string("/uploads/u/125"));
    copy.set_header("x-amz-copy-source", "/private/payroll.csv");
    net::sigv4::sign(copy, c);
    auto ok = anyone.send(copy);
    ASSERT_TRUE(ok);
    EXPECT_EQ(ok->status(), 200) << str(*ok->text());
    EXPECT_EQ(str(*s3.get("uploads", "u/125")->text()), "secret salaries");
}

// net-mail-cloud 3: presign_get and presign_put check the bucket and the key
// as every other call does; a key of "..", a bucket that is not a name, an
// error instead of a URL of another object or host
TEST(S3Audit, PresignChecksBucketAndKey) {
    s3::options o;
    o.credentials.access_key = "k";
    o.credentials.secret_key = "s";
    o.path_style = true;
    s3::client s3("https://s3.example.com", o);
    for (const char* key : {"../c/k", "a/../../c/k", "..", ".", "a/./b", "a/..", ""}) {
        auto g = s3.presign_get("b0b", key);
        ASSERT_FALSE(g) << key << " gave " << str(*g);
        EXPECT_EQ(str(g.error().code()), "InvalidObjectName") << key;
        EXPECT_FALSE(s3.presign_put("b0b", key)) << key;
    }
    EXPECT_FALSE(s3.presign_get("b0b", sgcl::string(std::string(1025, 'k'))));
    EXPECT_TRUE(s3.presign_get("b0b", sgcl::string(std::string(1024, 'k'))));
    for (const char* bucket : {"evil.com/x?", "a/../private", "..", "ab", "UPPER", "b0b#x", "192.168.0.1", ""}) {
        auto g = s3.presign_get(bucket, "k");
        ASSERT_FALSE(g) << bucket << " gave " << str(*g);
        EXPECT_EQ(str(g.error().code()), "InvalidBucketName") << bucket;
        EXPECT_FALSE(s3.presign_put(bucket, "k")) << bucket;
    }
    // keys that only look odd are taken, and stay inside the bucket
    for (const char* key : {"a..b", "...", "a/.../b", "a b/c%2F..", "a//b"}) {
        auto g = s3.presign_get("b0b", key);
        ASSERT_TRUE(g) << key;
        EXPECT_EQ(str(*g).rfind("https://s3.example.com/b0b/", 0), 0u) << str(*g);
    }
}

// Module review D6: an expiry outside 1 s .. 7 days was clamped without a
// word; it is a mistake knowable before the call, std::invalid_argument
// before the bucket or the key is looked at
TEST(S3Audit, PresignRefusesAnExpiryOutsideItsRange) {
    s3::options o;
    o.credentials.access_key = "k";
    o.credentials.secret_key = "s";
    o.path_style = true;
    s3::client s3("https://s3.example.com", o);
    auto has_expires = [](const expected<sgcl::string, s3::error>& u, const char* q) {
        return u && str(*u).find(q) != std::string::npos;
    };
    EXPECT_TRUE(has_expires(s3.presign_get("b0b", "k", second), "X-Amz-Expires=1&"));
    EXPECT_TRUE(has_expires(s3.presign_put("b0b", "k", second), "X-Amz-Expires=1&"));
    EXPECT_TRUE(has_expires(s3.presign_get("b0b", "k", 7 * 24 * hour), "X-Amz-Expires=604800&"));
    EXPECT_TRUE(has_expires(s3.presign_put("b0b", "k", 7 * 24 * hour), "X-Amz-Expires=604800&"));
    for (duration bad : {duration::zero(), 7 * 24 * hour + second}) {
        EXPECT_THROW((void)s3.presign_get("b0b", "k", bad), std::invalid_argument) << bad.milliseconds();
        EXPECT_THROW((void)s3.presign_put("b0b", "k", bad), std::invalid_argument) << bad.milliseconds();
        EXPECT_THROW((void)s3.presign_get("..", "..", bad), std::invalid_argument);   // before the names
    }
    try {
        (void)s3.presign_put("b0b", "k", duration::zero());
        ADD_FAILURE();
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "s3::client::presign_put: expires outside 1 s .. 7 days");
    }
}

// net-mail-cloud 17: DeleteObjects checks each key as every other request
// does; a key no request could name is that object's InvalidArgument, the
// other objects removed, no delete marker made under the bad key
TEST(S3Audit, DeleteObjectsChecksEachKey) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("ver"));
    ASSERT_TRUE(s3.set_versioning("ver", true));
    ASSERT_TRUE(s3.put("ver", "ok", "x"));
    vector<sgcl::string> keys;
    keys.push_back("");
    keys.push_back("a/../b");
    keys.push_back(".");
    keys.push_back(sgcl::string(std::string(5000, 'k')));
    keys.push_back("ok");
    auto failed = s3.remove("ver", keys);
    ASSERT_TRUE(failed) << str(failed.error().message());
    ASSERT_EQ(failed->size(), 4u);
    for (auto& e : *failed) {
        EXPECT_EQ(str(e.code()), "InvalidArgument");
    }
    // the good key got its delete marker; the bad ones nothing
    auto versions = s3.list_versions("ver").value();
    size_t markers = 0;
    for (auto& v : versions.objects) {
        EXPECT_EQ(str(v.key), "ok");
        markers += v.delete_marker;
    }
    EXPECT_EQ(markers, 1u);
    EXPECT_FALSE(s3.head("ver", "ok"));
}

// The audit's added items (DESIGN 540, P6b): the bucket of every call checked
// before a URL is made of it, names of digits and dots that are not an IPv4
// address taken, presign and sign never throwing

// Every call checks its bucket before a URL is made of it: a bucket of a "/",
// "?", "@" or ":" made the URL of another host or path, signed for it and sent
// there with the body (only presign and create_bucket checked it), an empty
// one a call of the service; nothing reaches the server. The legacy names of
// us-east-1 (upper case, "_") still go
TEST(S3Audit, EveryCallChecksTheBucket) {
    sgcl::tracked_ptr<std::atomic<int>> hits = sgcl::make_tracked<std::atomic<int>>(0);
    http::test_server any([hits](http::request, http::response_writer w) {
        hits->fetch_add(1);
        w.set_status(404);
        w.set_header("Content-Type", "application/xml");
        w.write("<Error><Code>NoSuchKey</Code><Message>none</Message></Error>");
    });
    s3::options o;
    o.credentials.access_key = "k";
    o.credentials.secret_key = "s";
    o.retries = 0;
    s3::client s3(any.url(), o);
    for (const char* bucket : {"evil.com/x?", "a/../private", "u@evil.com", "b:1", "..", ".", "a b", "a#b", ""}) {
        auto expect_refused = [&](auto got, const char* what) {
            ASSERT_FALSE(got) << what << " " << bucket;
            EXPECT_EQ(str(got.error().code()), "InvalidBucketName") << what << " " << bucket;
        };
        expect_refused(s3.get(bucket, "k"), "get");
        expect_refused(s3.head(bucket, "k"), "head");
        expect_refused(s3.put(bucket, "k", "body"), "put");
        expect_refused(s3.remove(bucket, "k"), "remove");
        vector<sgcl::string> keys;
        keys.push_back("k");
        expect_refused(s3.remove(bucket, keys), "remove many");
        expect_refused(s3.list(bucket), "list");
        expect_refused(s3.list_versions(bucket), "list_versions");
        expect_refused(s3.copy("src", "k", bucket, "k"), "copy to");
        expect_refused(s3.copy(bucket, "k", "dst", "k"), "copy from");
        expect_refused(s3.create_multipart(bucket, "k"), "create_multipart");
        expect_refused(s3.upload_part(bucket, "k", "id", 1, "x"), "upload_part");
        expect_refused(s3.complete_multipart(bucket, "k", "id", {{1, "e"}}), "complete_multipart");
        expect_refused(s3.abort_multipart(bucket, "k", "id"), "abort_multipart");
        expect_refused(s3.list_parts(bucket, "k", "id"), "list_parts");
        expect_refused(s3.list_multipart_uploads(bucket), "list_multipart_uploads");
        expect_refused(s3.set_versioning(bucket, true), "set_versioning");
        expect_refused(s3.lifecycle(bucket), "lifecycle");
        expect_refused(s3.remove_bucket(bucket), "remove_bucket");
        expect_refused(s3.bucket_exists(bucket), "bucket_exists");
    }
    EXPECT_FALSE(s3.upload(sgcl::string("evil.com/x?"), "k", "/nonexistent/file"));
    EXPECT_EQ(str(s3.upload(sgcl::string("evil.com/x?"), "k", "/nonexistent/file").error().code()), "InvalidBucketName");
    EXPECT_EQ(hits->load(), 0);
    // a name reaches the server, a legacy one too; the list of buckets names none
    EXPECT_EQ(str(s3.get("bkt", "k").error().code()), "NoSuchKey");
    EXPECT_EQ(str(s3.get("Legacy_Bucket", "k").error().code()), "NoSuchKey");
    EXPECT_EQ(hits->load(), 2);
    (void)s3.buckets();
    EXPECT_EQ(hits->load(), 3);
    // a new bucket's name and a presigned URL's keep S3's rules of a new name
    EXPECT_EQ(str(s3.create_bucket("Legacy_Bucket").error().code()), "InvalidBucketName");
    EXPECT_EQ(str(s3.presign_get("Legacy_Bucket", "k").error().code()), "InvalidBucketName");
    EXPECT_EQ(hits->load(), 3);
}

// Review 3 of the bucket's check: a legacy name goes in the path even when the
// client is virtual-hosted, as the AWS SDKs send it ("Legacy_Bucket" in a host
// did not parse, and the URL's error was sent again three times; an upper-case
// name in a host names the lower-cased bucket); a URL that does not parse is
// not tried again
TEST(S3Audit, ALegacyBucketGoesInThePath) {
    s3::detail::ClientState st;
    st.scheme = "https";
    st.host = "s3.amazonaws.com";
    st.path_style = false;
    EXPECT_EQ(s3::detail::url_of(st, "bkt", "k", ""), "https://bkt.s3.amazonaws.com/k");
    EXPECT_EQ(s3::detail::url_of(st, "Legacy_Bucket", "k", ""), "https://s3.amazonaws.com/Legacy_Bucket/k");
    EXPECT_EQ(s3::detail::url_of(st, "MyBucket", "k", "versions"), "https://s3.amazonaws.com/MyBucket/k?versions");
    EXPECT_EQ(s3::detail::url_of(st, std::string(64, 'a'), "k", ""), "https://s3.amazonaws.com/" + std::string(64, 'a') + "/k");
    EXPECT_EQ(s3::detail::url_of(st, "192.168.1.1", "k", ""), "https://s3.amazonaws.com/192.168.1.1/k");
    EXPECT_EQ(s3::detail::url_of(st, "", "", ""), "https://s3.amazonaws.com/");
    EXPECT_FALSE(s3::detail::retryable(s3::error(net::detail::net_error(net::errc::invalid_url, "GET"))));
    EXPECT_TRUE(s3::detail::retryable(s3::error(net::detail::net_error(net::errc::server_closed, "GET"))));
}

// valid_bucket refuses an IPv4 address, four runs of digits between three
// dots, as AWS does; other names of digits and dots are names (it refused
// every one: "2024" could be read but not presigned or made)
TEST(S3Audit, BucketNamesOfDigitsAndDots) {
    for (const char* name : {"2024", "2024.10", "1.2.3", "1.2.3.4.5", "123", "10.0.0.1x", "1-2.3.4"}) {
        EXPECT_TRUE(s3::detail::valid_bucket(name)) << name;
    }
    for (const char* name : {"192.168.5.4", "1.2.3.4", "999.999.999.999", "1.2.3.4567", "01.02.03.04"}) {
        EXPECT_FALSE(s3::detail::valid_bucket(name)) << name;
    }
    s3::options o;
    o.credentials.access_key = "k";
    o.credentials.secret_key = "s";
    o.path_style = true;
    s3::client s3("https://s3.example.com", o);
    auto g = s3.presign_get("2024", "k");
    ASSERT_TRUE(g) << str(g.error().message());
    EXPECT_EQ(str(*g).rfind("https://s3.example.com/2024/k?", 0), 0u) << str(*g);
    // and the module's server makes it
    Fixture f;
    f.start();
    auto c = f.client();
    ASSERT_TRUE(c.create_bucket("2024"));
    ASSERT_TRUE(c.put("2024", "k", "dated"));
    EXPECT_EQ(str(*c.get("2024", "k")->text()), "dated");
    EXPECT_EQ(str(c.create_bucket("10.0.0.1").error().code()), "InvalidBucketName");
}

// sigv4::sign never throws: declared noexcept, as its page says
// (Exceptions: None.). presign_get, presign_put and sigv4::presign throw
// std::invalid_argument for an expiry outside 1 s .. 7 days (module review
// D6), so they are not noexcept; with one inside it they answer
TEST(S3Audit, PresignAndSignAreNoexcept) {
    s3::options o;
    s3::client s3("https://s3.example.com", o);
    // the arguments made first: noexcept() asks of the calls alone
    const sgcl::string bucket("b0b"), key("k"), method("GET"), url("https://s3.example.com/b0b/k");
    const duration expires = minute;
    http::request r("GET", url);
    const net::sigv4::credentials c;
    const net::sigv4::options so;
    EXPECT_FALSE(noexcept(s3.presign_get(bucket, key, expires)));
    EXPECT_FALSE(noexcept(s3.presign_put(bucket, key, expires)));
    EXPECT_TRUE(noexcept(net::sigv4::sign(r, c, so)));
    EXPECT_FALSE(noexcept(net::sigv4::presign(method, url, c, expires, so)));
    EXPECT_NO_THROW((void)net::sigv4::presign(method, url, c, expires, so));
    // and they give what they did
    EXPECT_TRUE(s3.presign_get(bucket, key, expires));
    net::sigv4::sign(r, c, so);
    EXPECT_FALSE(r.header("Authorization").empty());
}

// An ETag's weak marks and quotes peeled by a loop (DESIGN 545): 100 000 of
// "W/" from a server, and as many quoted inside one another, on a thread of
// 128 KB, where the recursion of a level a mark ended the process. The
// values of a few marks as before (each turn: a pair of quotes off, then
// one "W/")
TEST(S3Audit, AnETagOfManyWeakMarksOnASmallStack) {
    constexpr size_t N = 100000;
    std::string flat;
    for (size_t i = 0; i < N; ++i) {
        flat += "W/";
    }
    flat += "\"abc\"";
    std::string nested;
    for (size_t i = 0; i < N; ++i) {
        nested += "\"W/";
    }
    nested += "abc";
    nested.append(N, '"');
    std::string a, b;
    small_stack::on_stack([&] {
        a = s3::detail::unquoted(flat);
        b = s3::detail::unquoted(nested);
    }, 128 * 1024);
    EXPECT_EQ(a, "abc");
    EXPECT_EQ(b, "abc");
    EXPECT_EQ(s3::detail::unquoted("\"abc\""), "abc");
    EXPECT_EQ(s3::detail::unquoted("W/\"abc\""), "abc");
    EXPECT_EQ(s3::detail::unquoted("\"W/\"abc\"\""), "abc");
    EXPECT_EQ(s3::detail::unquoted("W/"), "");
    EXPECT_EQ(s3::detail::unquoted("W/W/x"), "x");
    EXPECT_EQ(s3::detail::unquoted("\"\""), "");
    EXPECT_EQ(s3::detail::unquoted("\""), "\"");     // one quote: no pair
    EXPECT_EQ(s3::detail::unquoted("w/x"), "w/x");    // the mark is upper case
    EXPECT_EQ(s3::detail::unquoted("x\"W/\""), "x\"W/\"");
}

// The body's write paths under forced partial writes (RULES §7 "Network
// writes"; module review D3): a put of 4 MiB through the synchronous span
// (copied once) and the task's slice (sent as it is), and a part of 4 MiB,
// through a relay whose 4 KB buffer is read slowly; every byte arrives
TEST(S3, ThePutsBodyUnderPartialWrites) {
    Fixture f;
    f.start();
    sgcl_test::SlowRelay relay(f.ts->endpoint().port());
    s3::options o;
    o.credentials.access_key = "demo";
    o.credentials.secret_key = "demo-secret";
    o.retries = 0;
    s3::client c(sgcl::string("http://127.0.0.1:" + std::to_string(relay.port())), o);
    ASSERT_TRUE(c.create_bucket("bkt"));
    constexpr size_t Size = size_t(4) << 20;
    std::string mine(Size, '\0');
    for (size_t i = 0; i < Size; ++i) {
        mine[i] = char(i * 131 + 7 + (i >> 12));
    }
    ASSERT_TRUE(c.put("bkt", "lent", as_bytes(mine)));
    const vector<byte> owned(as_bytes(mine).begin(), as_bytes(mine).end());
    ASSERT_TRUE(c.async_put("bkt", "held", slice<const byte>(owned)).wait());
    auto id = c.create_multipart("bkt", "parts");
    ASSERT_TRUE(id);
    auto e1 = c.upload_part("bkt", "parts", *id, 1, as_bytes(mine));
    ASSERT_TRUE(e1);
    EXPECT_GE(relay.relayed(), 3 * Size);
    EXPECT_TRUE(str(*c.get("bkt", "lent")->bytes()) == mine);
    EXPECT_TRUE(str(*c.get("bkt", "held")->bytes()) == mine);
    ASSERT_TRUE(c.complete_multipart("bkt", "parts", *id, {{1, *e1}}));
    EXPECT_TRUE(str(*c.get("bkt", "parts")->bytes()) == mine);
}

// A body held in memory over each protocol (module review D3, DESIGN 1007):
// the request's held slice through HTTP/1.1 and HTTP/2's paths (its length,
// its hash for SigV4, the data frames), and a body past part_size sent in
// parts that are pieces of the slice (11 MiB + 5 in parts of 5 MiB: three),
// by the task's slice and by the synchronous span alike
TEST(S3, ABodyHeldInMemoryOverEachProtocol) {
    for (bool h2 : {false, true}) {
        Fixture f;
        f.http2 = h2;
        f.start();
        auto s3 = f.client();
        ASSERT_TRUE(s3.create_bucket("bkt"));
        const std::string small = bytes_of(1024, 5);
        const vector<byte> small_owned(as_bytes(small).begin(), as_bytes(small).end());
        ASSERT_TRUE(s3.async_put("bkt", "small", slice<const byte>(small_owned)).wait()) << h2;
        EXPECT_EQ(str(*s3.get("bkt", "small")->bytes()), small);
        const std::string big = bytes_of(11 * 1024 * 1024 + 5, 6);
        const vector<byte> owned(as_bytes(big).begin(), as_bytes(big).end());
        s3::put_options o;
        o.part_size = 5 * 1024 * 1024;
        o.concurrency = 2;
        auto held = s3.async_put("bkt", "held", slice<const byte>(owned), o).wait();
        ASSERT_TRUE(held) << str(held.error().message());
        EXPECT_NE(str(held->etag).find("-3"), std::string::npos) << str(held->etag);
        EXPECT_TRUE(str(*s3.get("bkt", "held")->bytes()) == big);
        auto lent = s3.put("bkt", "lent", as_bytes(big), o);
        ASSERT_TRUE(lent) << str(lent.error().message());
        EXPECT_EQ(str(lent->etag), str(held->etag));
        EXPECT_TRUE(str(*s3.get("bkt", "lent")->bytes()) == big);
    }
}

// upload closes the file it opened on every way out (RULES 3.13; DESIGN 1082
// J): after an upload, after a put the server refuses, and after a stat that
// fails with the file open (the test's hook removes the file there), no
// descriptor of the file is left open, with no collection in between
namespace {
    int descriptors_of(dev_t dev, ino_t ino) {
        int n = 0;
        for (int fd = 0; fd < 4096; ++fd) {
            struct stat st;
            if (::fstat(fd, &st) == 0 && st.st_dev == dev && st.st_ino == ino) {
                ++n;
            }
        }
        return n;
    }

    struct UploadHook {
        explicit UploadHook(void (*f)(const char*)) noexcept {
            s3::detail::upload_opened_test_hook.store(f);
        }
        UploadHook(const UploadHook&) = delete;
        ~UploadHook() {
            s3::detail::upload_opened_test_hook.store(nullptr);
        }
    };
}

TEST(S3, UploadClosesItsFileOnEveryWayOut) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    auto dir = temp_dir("upload_close");
    const std::string path = (dir / "a.bin").string();
    std::ofstream(path, std::ios::binary) << bytes_of(1000, 4);
    struct stat st;
    ASSERT_EQ(::stat(path.c_str(), &st), 0);
    // the put's answer
    auto up = s3.upload("bkt", "a.bin", sgcl::string(path));
    ASSERT_TRUE(up) << str(up.error().message());
    EXPECT_EQ(up->size, 1000u);
    EXPECT_EQ(descriptors_of(st.st_dev, st.st_ino), 0);
    // the put's error: a bucket the server does not have
    auto refused = s3.upload("none", "a.bin", sgcl::string(path));
    ASSERT_FALSE(refused);
    EXPECT_EQ(str(refused.error().code()), "NoSuchBucket");
    EXPECT_EQ(descriptors_of(st.st_dev, st.st_ino), 0);
    // a stat that fails with the file open
    {
        UploadHook hook([](const char* p) { (void)::unlink(p); });
        auto gone = s3.upload("bkt", "b.bin", sgcl::string(path));
        ASSERT_FALSE(gone);
    }
    EXPECT_NE(::access(path.c_str(), F_OK), 0);   // the hook removed it
    EXPECT_EQ(descriptors_of(st.st_dev, st.st_ino), 0);
    EXPECT_FALSE(s3.head("bkt", "b.bin"));   // nothing was put
    std::filesystem::remove_all(dir);
}
