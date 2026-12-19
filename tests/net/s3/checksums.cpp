//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// S3's flexible checksums (x-amz-checksum-*) and aws-chunked's trailers
// between the module's client and server: each algorithm against the
// catalogue's check values and a Python computation; a checksum that does
// not hold refused (BadDigest) and nothing written; the trailer unsigned
// (over HTTPS) and signed (over plain HTTP), a chunk's and the trailer's
// signature broken; a multipart upload's composite checksum and a
// CRC64NVME one of the whole object; GET's x-amz-checksum-mode and the
// client's check of the body; a copy's checksum. Python's oracle
// (tests/net/s3/python/sigv4.py put-trailer) frames the bodies as botocore
// does, signs them apart, and computes the CRCs bit by bit.
#include <tests/net/capped_starts.h>
#include <tests/net/s3/common.h>
#include <sgcl/io/file.h>
#include <src/net/s3/types_state.h>

#include <cctype>
#include <chrono>
#include <string>

using namespace s3_test;

namespace {
    net::sigv4::credentials demo() {
        net::sigv4::credentials c;
        c.access_key = "demo";
        c.secret_key = "demo-secret";
        return c;
    }

    http::response send_signed(const Fixture& f, http::request req) {
        net::sigv4::sign(req, demo());
        return f.ts->client().send(req).value();
    }

    std::string code_of(const http::response& r) {
        std::string t = str(*r.text());
        size_t a = t.find("<Code>");
        return a == std::string::npos ? std::string() : t.substr(a + 6, t.find("</Code>") - a - 6);
    }

    // The base64 checksum of bytes, as the module's client sends it
    std::string sum_of(s3::checksum c, const std::string& data) {
        s3::detail::Checksummer k(c);
        k.update(as_bytes(data));
        return k.base64();
    }

    s3::client client_with(const Fixture& f, s3::checksum c) {
        s3::options o;
        o.credentials.access_key = "demo";
        o.credentials.secret_key = "demo-secret";
        o.http = f.ts->client();
        o.retries = 0;
        o.checksum = c;
        return s3::client(f.url(), o);
    }

    // A reader of the test's bytes (owned by a file of the test's)
    io::reader file_of(const std::filesystem::path& dir, const std::string& name, const std::string& data) {
        std::string path = (dir / name).string();
        std::ofstream(path, std::ios::binary) << data;
        return io::reader(io::open(sgcl::string(path)).value());
    }

    const s3::checksum all[] = {s3::checksum::crc32, s3::checksum::crc32c, s3::checksum::crc64nvme, s3::checksum::sha1, s3::checksum::sha256};
}

TEST(S3Checksums, TheCataloguesCheckValues) {
    // the CRC catalogue's check: the CRC of "123456789" (big-endian bytes, base64)
    EXPECT_EQ(sum_of(s3::checksum::crc32, "123456789"), "y/Q5Jg==");      // CBF43926
    EXPECT_EQ(sum_of(s3::checksum::crc32c, "123456789"), "4waSgw==");     // E3069283
    EXPECT_EQ(sum_of(s3::checksum::crc64nvme, "123456789"), "rosUhgp5mIg=");   // AE8B14860A799888
    EXPECT_EQ(sum_of(s3::checksum::sha1, "hello"), "qvTGHdzF6KLavt4PO0gs2a6pQ00=");
    EXPECT_EQ(sum_of(s3::checksum::sha256, "hello"), "LPJNul+wow4m6DsqxbninhsWHlwfp0JecwQzYpOLmCQ=");
    EXPECT_EQ(sum_of(s3::checksum::crc64nvme, "hello"), "M3eFcAZSQlc=");
    EXPECT_EQ(str(s3::to_string(s3::checksum::crc64nvme)), "CRC64NVME");
    EXPECT_TRUE(s3::to_string(s3::checksum::none).empty());
    EXPECT_EQ(s3::detail::checksum_field(s3::checksum::sha256), "x-amz-checksum-sha256");
    EXPECT_EQ(s3::detail::checksum_named("Crc32C"), s3::checksum::crc32c);
    EXPECT_EQ(s3::detail::checksum_named("md5"), s3::checksum::none);
    EXPECT_TRUE(s3::detail::checksum_raw(s3::checksum::crc32, "AAAA").empty());   // 3 bytes, not 4
}

TEST(S3Checksums, EachAlgorithmWrittenKeptAndGiven) {
    Fixture f;
    f.start();
    ASSERT_TRUE(f.client().create_bucket("bkt"));
    auto dir = temp_dir("sums");
    for (auto c : all) {
        auto s3 = client_with(f, c);
        std::string key = "bytes-" + str(s3::to_string(c));
        auto w = s3.put("bkt", sgcl::string(key), "hello");
        ASSERT_TRUE(w) << key << ": " << str(w.error().message());
        EXPECT_EQ(w->checksum_algorithm, c);
        EXPECT_EQ(str(w->checksum), sum_of(c, "hello"));
        // HEAD and GET give it when asked, and only then
        EXPECT_TRUE(s3.head("bkt", sgcl::string(key))->checksum.empty());
        auto h = s3.head("bkt", sgcl::string(key), {.verify_checksum = true});
        ASSERT_TRUE(h);
        EXPECT_EQ(h->checksum_algorithm, c);
        EXPECT_EQ(str(h->checksum), sum_of(c, "hello"));
        auto g = s3.get("bkt", sgcl::string(key), {.verify_checksum = true});
        ASSERT_TRUE(g);
        EXPECT_EQ(str(*g->text()), "hello");
        // a stream: its checksum in the trailer (signed chunks over plain HTTP)
        std::string data = bytes_of(200000, unsigned(c) + 1);
        std::string skey = "stream-" + str(s3::to_string(c));
        auto ws = s3.put("bkt", sgcl::string(skey), file_of(dir, skey, data), uint64_t(data.size()));
        ASSERT_TRUE(ws) << skey << ": " << str(ws.error().message());
        auto hs = s3.head("bkt", sgcl::string(skey), {.verify_checksum = true});
        EXPECT_EQ(str(hs->checksum), sum_of(c, data));
        auto gs = s3.get("bkt", sgcl::string(skey), {.verify_checksum = true});
        EXPECT_TRUE(str(*gs->bytes()) == data);
    }
    // none sent: the server's CRC64NVME of its own, given back, the read checked against it
    auto plain = client_with(f, s3::checksum::none);
    auto w = plain.put("bkt", "plain", "x");
    ASSERT_TRUE(w);
    EXPECT_EQ(w->checksum_algorithm, s3::checksum::crc64nvme);
    auto ph = plain.head("bkt", "plain", {.verify_checksum = true});
    EXPECT_EQ(ph->checksum_algorithm, s3::checksum::crc64nvme);
    EXPECT_EQ(str(ph->checksum), sum_of(s3::checksum::crc64nvme, "x"));
    EXPECT_EQ(str(*plain.get("bkt", "plain", {.verify_checksum = true})->text()), "x");
    // a range: no checksum of the whole with a part of it
    auto r = f.client().get("bkt", "bytes-CRC32", {.range = s3::byte_range{0, 1}, .verify_checksum = true});
    ASSERT_TRUE(r);
    EXPECT_TRUE(r->info().checksum.empty());
    EXPECT_EQ(str(*r->text()), "he");
    // a listing names the algorithm
    auto l = f.client().list("bkt", {.prefix = "bytes-SHA1"});
    ASSERT_EQ(l->objects.size(), 1u);
    EXPECT_EQ(l->objects[0].checksum_algorithm, s3::checksum::sha1);
    std::filesystem::remove_all(dir);
}

TEST(S3Checksums, OverHttpsTheTrailerUnsigned) {
    Fixture f;
    f.tls = true;
    f.start();
    auto s3 = client_with(f, s3::checksum::crc64nvme);
    ASSERT_TRUE(s3.create_bucket("bkt"));
    auto dir = temp_dir("sums-tls");
    std::string data = bytes_of(150001, 3);
    auto w = s3.put("bkt", "s", file_of(dir, "s", data), uint64_t(data.size()));
    ASSERT_TRUE(w) << str(w.error().message());
    EXPECT_EQ(str(s3.head("bkt", "s", {.verify_checksum = true})->checksum), sum_of(s3::checksum::crc64nvme, data));
    std::filesystem::remove_all(dir);
}

TEST(S3Checksums, WhatDoesNotHoldIsRefused) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    // a field's checksum of other bytes: BadDigest, nothing written
    for (auto c : all) {
        http::request req("PUT", f.url() + sgcl::string("/bkt/bad"));
        req.set_header(sgcl::string(s3::detail::checksum_field(c)), sgcl::string(sum_of(c, "other")));
        req.set_body(sgcl::string("data"));
        auto r = send_signed(f, req);
        EXPECT_EQ(r.status(), 400) << str(s3::to_string(c));
        EXPECT_EQ(code_of(r), "BadDigest");
        EXPECT_FALSE(s3.head("bkt", "bad"));
    }
    // a value that is no checksum of its algorithm; two algorithms; an unknown one
    {
        http::request req("PUT", f.url() + sgcl::string("/bkt/bad"));
        req.set_header("x-amz-checksum-crc32", "not base64!");
        req.set_body(sgcl::string("data"));
        EXPECT_EQ(code_of(send_signed(f, req)), "InvalidRequest");
    }
    {
        http::request req("PUT", f.url() + sgcl::string("/bkt/bad"));
        req.set_header("x-amz-checksum-crc32", sgcl::string(sum_of(s3::checksum::crc32, "data")));
        req.set_header("x-amz-checksum-sha1", sgcl::string(sum_of(s3::checksum::sha1, "data")));
        req.set_body(sgcl::string("data"));
        EXPECT_EQ(code_of(send_signed(f, req)), "InvalidRequest");
    }
    {
        http::request req("PUT", f.url() + sgcl::string("/bkt/bad"));
        req.set_header("x-amz-sdk-checksum-algorithm", "MD5");
        req.set_body(sgcl::string("data"));
        EXPECT_EQ(code_of(send_signed(f, req)), "InvalidRequest");
    }
    // the algorithm alone: the server computes and keeps it
    {
        http::request req("PUT", f.url() + sgcl::string("/bkt/sdk"));
        req.set_header("x-amz-sdk-checksum-algorithm", "SHA256");
        req.set_body(sgcl::string("data"));
        auto r = send_signed(f, req);
        EXPECT_EQ(r.status(), 200);
        EXPECT_EQ(str(r.header("x-amz-checksum-sha256")), sum_of(s3::checksum::sha256, "data"));
    }
    // unsigned trailer: a wrong checksum, the trailer missing, a trailer not named
    auto trailer_put = [&](const std::string& key, const std::string& body, const char* named) {
        http::request req("PUT", f.url() + sgcl::string("/bkt/" + key));
        req.set_header("X-Amz-Content-Sha256", "STREAMING-UNSIGNED-PAYLOAD-TRAILER");
        req.set_header("Content-Encoding", "aws-chunked");
        req.set_header("X-Amz-Decoded-Content-Length", "5");
        if (named) {
            req.set_header("X-Amz-Trailer", named);
        }
        req.set_body(sgcl::string(body));
        return send_signed(f, req);
    };
    std::string good = sum_of(s3::checksum::crc32, "hello");
    EXPECT_EQ(trailer_put("t1", "5\r\nhello\r\n0\r\nx-amz-checksum-crc32:" + good + "\r\n\r\n", "x-amz-checksum-crc32").status(), 200);
    EXPECT_EQ(code_of(trailer_put("t2", "5\r\nhello\r\n0\r\nx-amz-checksum-crc32:" + sum_of(s3::checksum::crc32, "hellO") + "\r\n\r\n", "x-amz-checksum-crc32")), "BadDigest");
    EXPECT_EQ(code_of(trailer_put("t3", "5\r\nhello\r\n0\r\n\r\n", "x-amz-checksum-crc32")), "MalformedTrailerError");
    EXPECT_EQ(code_of(trailer_put("t4", "5\r\nhello\r\n0\r\nx-amz-checksum-crc32:" + good + "\r\n\r\n", "x-amz-checksum-md5")), "InvalidRequest");
    EXPECT_EQ(trailer_put("t5", "5\r\nhello\r\n0\r\nx-amz-checksum-crc32:" + good + "\r\n\r\n", nullptr).status(), 200);   // a trailer not asked for: passed over
    EXPECT_EQ(code_of(trailer_put("t6", "5\r\nhello\r\n0\r\nno colon\r\n\r\n", nullptr)), "IncompleteBody");
    EXPECT_FALSE(s3.head("bkt", "t2"));
    EXPECT_FALSE(s3.head("bkt", "t3"));
    // aws-chunked without x-amz-decoded-content-length
    {
        http::request req("PUT", f.url() + sgcl::string("/bkt/nolen"));
        req.set_header("X-Amz-Content-Sha256", "STREAMING-UNSIGNED-PAYLOAD-TRAILER");
        req.set_body(sgcl::string("5\r\nhello\r\n0\r\n\r\n"));
        EXPECT_EQ(send_signed(f, req).status(), 411);
    }
}

// Signed chunks with a signed trailer, made by the module's writer: whole,
// a chunk's byte changed, the trailer's value changed after its signing
TEST(S3Checksums, TheSignedTrailer) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    auto dir = temp_dir("signed-trailer");
    std::string data = bytes_of(70000, 5);
    std::string path = (dir / "d.bin").string();
    std::ofstream(path, std::ios::binary) << data;
    for (int tamper = 0; tamper < 3; ++tamper) {
        net::sigv4::options o;
        o.time = time::now();
        std::string key = "st" + std::to_string(tamper);
        http::request req("PUT", f.url() + sgcl::string("/bkt/" + key));
        std::string sum = sum_of(s3::checksum::sha256, data);
        sgcl::vector<sgcl::pair<sgcl::string, sgcl::string>> shape = {{"x-amz-checksum-sha256", sgcl::string(sum)}};
        uint64_t length = net::sigv4::chunked_length(data.size(), 65536, shape, true);
        req.set_header("X-Amz-Content-Sha256", sgcl::string(net::sigv4::streaming_trailer_payload_hash));
        req.set_header("Content-Encoding", "aws-chunked");
        req.set_header("X-Amz-Decoded-Content-Length", sgcl::string(std::to_string(data.size())));
        req.set_header("X-Amz-Trailer", "x-amz-checksum-sha256");
        req.set_header("Content-Length", sgcl::string(std::to_string(length)));
        net::sigv4::sign(req, demo(), o);
        auto seed = net::sigv4::signature_of(req);
        req.headers().erase("Content-Length");
        auto encoded = io::read_all(net::sigv4::chunked_writer(io::open(sgcl::string(path)).value(), seed, demo(), o, 65536, [sum]() {
                           return sgcl::vector<sgcl::pair<sgcl::string, sgcl::string>>{{"x-amz-checksum-sha256", sgcl::string(sum)}};
                       })).value();
        std::string wire = str(encoded);
        ASSERT_EQ(wire.size(), length);
        if (tamper == 1) {
            wire[100] ^= 1;   // a byte of the first chunk's data
        } else if (tamper == 2) {
            size_t at = wire.find("x-amz-checksum-sha256:") + 22;
            wire.replace(at, sum.size(), sum_of(s3::checksum::sha256, data + "!"));
        }
        req.set_body(sgcl::string(wire));
        auto r = f.ts->client().send(req).value();
        if (tamper == 0) {
            EXPECT_EQ(r.status(), 200) << str(*r.text());
            EXPECT_EQ(str(s3.head("bkt", sgcl::string(key), {.verify_checksum = true})->checksum), sum);
        } else {
            EXPECT_EQ(r.status(), 403) << tamper;
            EXPECT_EQ(code_of(r), "SignatureDoesNotMatch");
            EXPECT_FALSE(s3.head("bkt", sgcl::string(key)));
        }
    }
    std::filesystem::remove_all(dir);
}

// A body framed and signed by Python, as botocore frames the unsigned
// trailer and as AWS's documentation signs the signed one
TEST(S3Checksums, PythonFramedBodies) {
    if (!test_helpers::have_tool("python3")) {
        GTEST_SKIP() << "no python3";
    }
    Fixture f;
    f.start();
    ASSERT_TRUE(f.client().create_bucket("pyb"));
    std::string script = (source_root() / "tests/net/s3/python/sigv4.py").string();
    auto put = [&](const char* mode, const char* alg, const char* tamper, const char* chunk = "7") {
        return run("python3 -I " + script + " put-trailer " + str(f.url()) + " pyb key-" + mode + "-" + alg + "-" + tamper + " 'hello trailer world' demo demo-secret us-east-1 " + mode + " " + alg + " " +
                   chunk + " " + tamper + " 2>&1");
    };
    for (const char* mode : {"unsigned", "signed"}) {
        for (const char* alg : {"crc32", "crc32c", "crc64nvme", "sha1", "sha256"}) {
            std::string out = put(mode, alg, "none");
            // "200 <the PUT's checksum field>\n<HEAD's checksum> <Python's>\n"
            ASSERT_EQ(out.substr(0, 4), "200 ") << mode << " " << alg << ": " << out;
            size_t nl = out.find('\n');
            std::string second = out.substr(nl + 1);
            size_t sp = second.find(' ');
            EXPECT_EQ(second.substr(0, sp), second.substr(sp + 1, second.size() - sp - 2)) << out;
            EXPECT_EQ(out.substr(4, nl - 4), second.substr(0, sp)) << out;
        }
        EXPECT_EQ(put(mode, "crc32", "checksum"), "400 BadDigest\n") << mode;
    }
    EXPECT_EQ(put("signed", "crc32", "data"), "403 SignatureDoesNotMatch\n");
    EXPECT_EQ(put("signed", "crc32c", "trailer"), "403 SignatureDoesNotMatch\n");
    EXPECT_EQ(put("signed", "sha1", "none", "64").substr(0, 4), "200 ");   // one chunk
}

TEST(S3Checksums, MultipartCompositeAndWhole) {
    Fixture f;
    f.start();
    ASSERT_TRUE(f.client().create_bucket("bkt"));
    std::string data = bytes_of((11 << 20) + 17, 7);
    // COMPOSITE: the CRC32 of the parts' CRC32s, "-3"
    {
        auto s3 = client_with(f, s3::checksum::crc32);
        auto w = s3.put("bkt", "big", as_bytes(data), {.part_size = 5 << 20});
        ASSERT_TRUE(w) << str(w.error().message());
        std::string raw;
        for (size_t at = 0; at < data.size(); at += 5 << 20) {
            s3::detail::Checksummer p(s3::checksum::crc32);
            p.update(as_bytes(data.substr(at, 5 << 20)));
            raw += p.raw();
        }
        std::string want = sum_of(s3::checksum::crc32, raw) + "-3";
        EXPECT_EQ(str(w->checksum), want);
        auto h = s3.head("bkt", "big", {.verify_checksum = true});
        EXPECT_EQ(str(h->checksum), want);
        // a composite one cannot check the body: read as it is
        auto g = s3.get("bkt", "big", {.verify_checksum = true});
        EXPECT_EQ(g->bytes()->size(), data.size());
    }
    // FULL_OBJECT: CRC64NVME of the whole, the parts' CRCs combined
    {
        auto s3 = client_with(f, s3::checksum::crc64nvme);
        auto w = s3.put("bkt", "whole", as_bytes(data), {.part_size = 5 << 20});
        ASSERT_TRUE(w) << str(w.error().message());
        EXPECT_EQ(str(w->checksum), sum_of(s3::checksum::crc64nvme, data));
        auto g = s3.get("bkt", "whole", {.verify_checksum = true});
        EXPECT_TRUE(str(*g->bytes()) == data);
    }
    // by hand: a part's checksum given at the end must be its own; parts listed with theirs
    {
        auto s3 = client_with(f, s3::checksum::sha256);
        auto id = s3.create_multipart("bkt", "hand").value();
        std::string part = data.substr(0, 5 << 20);
        auto e1 = s3.upload_part("bkt", "hand", id, 1, as_bytes(part)).value();
        auto e2 = s3.upload_part("bkt", "hand", id, 2, "tail").value();
        auto parts = s3.list_parts("bkt", "hand", id).value();
        ASSERT_EQ(parts.size(), 2u);
        EXPECT_EQ(str(parts[0].checksum), sum_of(s3::checksum::sha256, part));
        EXPECT_EQ(str(parts[1].checksum), sum_of(s3::checksum::sha256, "tail"));
        http::request req("POST", f.url() + sgcl::string("/bkt/hand?uploadId=") + id);
        req.set_body(sgcl::string("<CompleteMultipartUpload><Part><PartNumber>1</PartNumber><ETag>\"" + str(e1) + "\"</ETag><ChecksumSHA256>" +
                                  sum_of(s3::checksum::sha256, "wrong") + "</ChecksumSHA256></Part><Part><PartNumber>2</PartNumber><ETag>\"" + str(e2) +
                                  "\"</ETag></Part></CompleteMultipartUpload>"));
        EXPECT_EQ(code_of(send_signed(f, req)), "InvalidPart");
        auto done = s3.complete_multipart("bkt", "hand", id, {{1, e1}, {2, e2}});
        ASSERT_TRUE(done) << str(done.error().message());
        EXPECT_EQ(done->checksum_algorithm, s3::checksum::sha256);
        EXPECT_EQ(str(done->checksum).substr(str(done->checksum).size() - 2), "-2");
    }
    // an upload of CRC32 with a part of SHA1: refused
    {
        auto s3 = client_with(f, s3::checksum::crc32);
        auto id = s3.create_multipart("bkt", "mixed").value();
        auto other = client_with(f, s3::checksum::sha1);
        auto e = other.upload_part("bkt", "mixed", id, 1, "x");
        ASSERT_FALSE(e);
        EXPECT_EQ(str(e.error().code()), "InvalidRequest");
        EXPECT_TRUE(s3.abort_multipart("bkt", "mixed", id));
    }
    // a type the algorithm has not
    {
        http::request req("POST", f.url() + sgcl::string("/bkt/x?uploads"));
        req.set_header("x-amz-checksum-algorithm", "SHA256");
        req.set_header("x-amz-checksum-type", "FULL_OBJECT");
        EXPECT_EQ(code_of(send_signed(f, req)), "InvalidRequest");
    }
}

TEST(S3Checksums, TheBodyCheckedOnRead) {
    auto dir = temp_dir("sums-read");
    Fixture f;
    f.start(s3::storage::directory(sgcl::string(dir.string())).value());
    auto s3 = client_with(f, s3::checksum::crc32c);
    ASSERT_TRUE(s3.create_bucket("bkt"));
    std::string data = bytes_of(4096, 11);
    ASSERT_TRUE(s3.put("bkt", "k", as_bytes(data)));
    // a copy: its checksum of the same algorithm
    auto c = s3.copy("bkt", "k", "bkt", "k2");
    ASSERT_TRUE(c);
    EXPECT_EQ(str(s3.head("bkt", "k2", {.verify_checksum = true})->checksum), sum_of(s3::checksum::crc32c, data));
    // the stored bytes damaged on disk: the checked read fails at its end, a plain one does not see it
    bool damaged = false;
    for (auto& e : std::filesystem::recursive_directory_iterator(dir)) {
        if (e.is_regular_file() && e.file_size() == data.size()) {
            std::fstream io(e.path(), std::ios::in | std::ios::out | std::ios::binary);
            io.seekp(10);
            io.put(char(data[10] ^ 0x55));
            damaged = true;
        }
    }
    ASSERT_TRUE(damaged);
    EXPECT_FALSE(s3.get("bkt", "k", {.verify_checksum = true})->bytes());
    EXPECT_FALSE(s3.download("bkt", "k", sgcl::string((dir / "out.bin").string()), {.verify_checksum = true}));
    EXPECT_FALSE(std::filesystem::exists(dir / "out.bin"));
    EXPECT_FALSE(std::filesystem::exists(dir / "out.bin.part"));
    EXPECT_EQ(s3.get("bkt", "k")->bytes()->size(), data.size());
    std::filesystem::remove_all(dir);
}

// A multipart object's parts read one at a time (?partNumber=), each with its
// checksum; an upload of no algorithm gets the whole object's CRC64NVME
TEST(S3Checksums, PartsAndTheDefault) {
    Fixture f;
    f.start();
    ASSERT_TRUE(f.client().create_bucket("bkt"));
    std::string data = bytes_of((10 << 20) + 5, 13);
    std::string part1 = data.substr(0, 5 << 20), part2 = data.substr(5 << 20, 5 << 20), part3 = data.substr(10 << 20);
    // SHA-256, composite: each part's own
    auto s3 = client_with(f, s3::checksum::sha256);
    ASSERT_TRUE(s3.put("bkt", "big", as_bytes(data), {.part_size = 5 << 20}));
    auto g1 = s3.get("bkt", "big", {.verify_checksum = true, .part_number = 1});
    ASSERT_TRUE(g1) << str(g1.error().message());
    EXPECT_EQ(str(g1->info().checksum), sum_of(s3::checksum::sha256, part1));
    EXPECT_TRUE(g1->content_range() == (sgcl::pair<uint64_t, uint64_t>(0, part1.size() - 1)));
    EXPECT_TRUE(str(*g1->bytes()) == part1);
    auto h3 = s3.head("bkt", "big", {.verify_checksum = true, .part_number = 3});
    ASSERT_TRUE(h3);
    EXPECT_EQ(h3->size, part3.size());
    EXPECT_EQ(str(h3->checksum), sum_of(s3::checksum::sha256, part3));
    auto g2 = s3.get("bkt", "big", {.part_number = 2});
    EXPECT_TRUE(g2->info().checksum.empty());   // not asked
    EXPECT_TRUE(str(*g2->bytes()) == part2);
    // past the parts: InvalidPartNumber; with a range: InvalidRequest; out of 1..10000: InvalidArgument
    EXPECT_EQ(str(s3.get("bkt", "big", {.part_number = 4}).error().code()), "InvalidPartNumber");
    EXPECT_EQ(str(s3.get("bkt", "big", {.range = s3::byte_range{0, 1}, .part_number = 1}).error().code()), "InvalidRequest");
    EXPECT_EQ(str(s3.get("bkt", "big", {.part_number = 10001}).error().code()), "InvalidArgument");
    // a single-part object: part 1 is the whole, part 2 none
    ASSERT_TRUE(s3.put("bkt", "small", "tiny"));
    auto s1 = s3.get("bkt", "small", {.verify_checksum = true, .part_number = 1});
    EXPECT_EQ(str(*s1->text()), "tiny");
    EXPECT_EQ(str(s1->info().checksum), sum_of(s3::checksum::sha256, "tiny"));
    EXPECT_EQ(str(s3.get("bkt", "small", {.part_number = 2}).error().code()), "InvalidPartNumber");
    // no algorithm: each part a CRC64NVME, the object the whole's
    auto plain = client_with(f, s3::checksum::none);
    auto w = plain.put("bkt", "plain", as_bytes(data), {.part_size = 5 << 20});
    ASSERT_TRUE(w) << str(w.error().message());
    auto h = plain.head("bkt", "plain", {.verify_checksum = true});
    EXPECT_EQ(h->checksum_algorithm, s3::checksum::crc64nvme);
    EXPECT_EQ(str(h->checksum), sum_of(s3::checksum::crc64nvme, data));
    auto p2 = plain.get("bkt", "plain", {.verify_checksum = true, .part_number = 2});
    EXPECT_EQ(str(p2->info().checksum), sum_of(s3::checksum::crc64nvme, part2));
    EXPECT_TRUE(str(*p2->bytes()) == part2);
}

// botocore's own PutObject (its signer, its AwsChunkedWrapper; CRC32C and
// CRC64NVME through awscrt, skipped without it): the unsigned
// trailer is the only form botocore makes (no signed-trailer form in it).
// Our writer frames the same bytes, our signer makes the same Authorization
// at the same time, and our server takes the request botocore sends.
// Skipped without botocore: SGCL_BOTOCORE_PYTHON, or the venv
// ~/Programming/oracles/venv-botocore, a python with botocore and nothing else
TEST(S3Checksums, BotocoreAgrees) {
    std::string python;
    if (const char* e = std::getenv("SGCL_BOTOCORE_PYTHON")) {
        python = e;
    } else {
        const char* home = std::getenv("HOME");
        python = std::string(home ? home : "") + "/Programming/oracles/venv-botocore/bin/python";
    }
    if (!std::filesystem::exists(python) || test_helpers::status_of(python + " -I -c 'import botocore' > /dev/null 2>&1", test_helpers::ProbeCap) != 0) {
        GTEST_SKIP() << "no python with botocore (SGCL_BOTOCORE_PYTHON)";
    }
    Fixture f;
    f.start();
    ASSERT_TRUE(f.client().create_bucket("bkt"));
    std::string script = (source_root() / "tests/net/s3/python/botocore_put.py").string();
    const std::string port = std::to_string(net::url::parse(f.url()).value().port().value());
    const std::string body = "hello trailer";
    // CRC32C and CRC64NVME are botocore's through awscrt: those two only when it is there
    const bool crt = test_helpers::status_of(python + " -I -c 'import awscrt' > /dev/null 2>&1", test_helpers::ProbeCap) == 0;
    for (const char* alg : {"crc32", "sha1", "sha256", "crc32c", "crc64nvme"}) {
        s3::checksum c = s3::detail::checksum_named(alg);
        if (!crt && (c == s3::checksum::crc32c || c == s3::checksum::crc64nvme)) {
            std::printf("[  NOTE    ] %s skipped: no awscrt beside botocore\n", alg);
            continue;
        }
        // what botocore makes at a fixed time
        std::string shown = run(python + " -I " + script + " show " + port + " bkt 'a b.txt' '" + body + "' demo demo-secret " + alg + " 20130524T000000Z 2>&1");
        size_t blank = shown.find("\n\n");
        ASSERT_NE(blank, std::string::npos) << shown;
        std::string head = shown.substr(0, blank + 1), hex = shown.substr(blank + 2);
        hex.erase(hex.find_last_not_of("\n") + 1);
        // a field by its name in any case (awscrt's signer writes some in lower case)
        auto field = [&](const std::string& name) {
            std::string lower_head = head, lower_name = name + ": ";
            for (char& ch : lower_head) {
                ch = char(std::tolower((unsigned char)ch));
            }
            for (char& ch : lower_name) {
                ch = char(std::tolower((unsigned char)ch));
            }
            size_t at = lower_head.find(lower_name);
            if (at != 0 && at != std::string::npos && head[at - 1] != '\n') {
                at = lower_head.find("\n" + lower_name);
                at = at == std::string::npos ? at : at + 1;
            }
            return at == std::string::npos ? std::string() : head.substr(at + lower_name.size(), head.find('\n', at) - at - lower_name.size());
        };
        // the framing: the same bytes from our writer, unsigned, of the same trailer
        std::string trailer_name = "x-amz-checksum-" + std::string(alg);
        std::string sum = sum_of(c, body);
        EXPECT_EQ(field("X-Amz-Trailer"), trailer_name);
        ASSERT_EQ(field("X-Amz-Content-SHA256"), "STREAMING-UNSIGNED-PAYLOAD-TRAILER") << head;
        net::sigv4::options o;
        o.time = time::datetime::from_unix(1369353600, time::zone::utc());
        auto dir = temp_dir("botocore");
        auto encoded = io::read_all(net::sigv4::chunked_writer(file_of(dir, "b", body), sgcl::string(), demo(), o, 65536, [trailer_name, sum]() {
                           return sgcl::vector<sgcl::pair<sgcl::string, sgcl::string>>{{sgcl::string(trailer_name), sgcl::string(sum)}};
                       })).value();
        std::string ours;
        for (auto b : encoded) {
            char h[3];
            std::snprintf(h, sizeof h, "%02x", unsigned(b));
            ours += h;
        }
        EXPECT_EQ(ours, hex) << alg;
        // the signature: ours over the fields botocore signed, at its time
        http::request req("PUT", sgcl::string("https://127.0.0.1:" + port + "/bkt/a%20b.txt"));
        for (const char* n : {"Content-Encoding", "X-Amz-Content-SHA256", "X-Amz-Decoded-Content-Length", "x-amz-sdk-checksum-algorithm", "X-Amz-Trailer"}) {
            req.set_header(sgcl::string(n), sgcl::string(field(n)));
        }
        net::sigv4::sign(req, demo(), o);
        EXPECT_EQ(str(req.header("Authorization")), field("Authorization")) << alg;
        // botocore's request, now, as it sends it, to our server
        std::string sent = run(python + " -I " + script + " send " + port + " bkt 'b " + alg + ".txt' '" + body + "' demo demo-secret " + alg + " 2>&1");
        EXPECT_EQ(sent, "200 \n") << alg;
        auto h = f.client().head("bkt", sgcl::string("b " + std::string(alg) + ".txt"), {.verify_checksum = true});
        ASSERT_TRUE(h) << alg;
        EXPECT_EQ(h->checksum_algorithm, c);
        EXPECT_EQ(str(h->checksum), sum);
        std::filesystem::remove_all(dir);
    }
}
