//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::sigv4: the AWS documentation's examples (S3's GET with a Range, PUT
// with Date and a storage class, GET of ?lifecycle and of a listing, the
// aws-chunked upload with its three chunk signatures, the presigned GET,
// the signing key of IAM's example and IAM's ListUsers with the path
// encoded twice), a signer written apart in Python agreeing on requests of
// odd keys and queries, and the server's side: verify of headers and of
// presigned URLs, every refusal (another key, secret, region, service, a
// time out of its window, an expired URL, a field changed, an unsigned
// Host), the chunks' reader on good and tampered bodies.
#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/expected_access.h>
#include <tests/common/memory_meter.h>
#include <tests/common/temp_dir.h>
#include <sgcl/encoding/hex.h>
#include <tests/source_root.h>
#include <sgcl/async.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/request_state.h>
#include <src/net/sigv4_state.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <string>
#include <system_error>
#include <type_traits>

using namespace sgcl;
namespace sigv4 = sgcl::net::sigv4;
namespace http = sgcl::net::http;

namespace {
    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    sigv4::credentials example() {
        sigv4::credentials c;
        c.access_key = "AKIAIOSFODNN7EXAMPLE";
        c.secret_key = "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY";
        return c;
    }

    sigv4::options at_2013(const char* region = "us-east-1", const char* service = "s3") {
        sigv4::options o;
        o.region = region;
        o.service = service;
        o.time = time::datetime::from_unix(1369353600, time::zone::utc());   // 20130524T000000Z
        return o;
    }

    std::string signature(const http::request& r) {
        return str(sigv4::signature_of(r));
    }

    // The request as a server gets it: the same method, target and fields
    http::request received(const http::request& sent, const std::string& body = {}) {
        auto u = sent.url();
        auto r = http::test_request(sent.method(), u.request_target(), sgcl::string(body));
        r.set_header("Host", u.host());
        for (auto f : sent.headers()) {
            if (f.first.as_string_view() != "Host" && sent.secret_header(f.first.as_string_view()).empty()) {
                r.set_header(f.first, f.second);
            }
        }
        // the session token, a secret field of the sent request (DESIGN
        // 1347), is a field like any on the wire
        if (const auto& t = sent.secret_header("X-Amz-Security-Token"); !t.empty()) {
            r.set_header("X-Amz-Security-Token", string(t.as_string_view()));
        }
        return r;
    }

    // The verifier's lookup: the secret of the example's key as a
    // crypto::secret_text (DESIGN 765), a literal converts
    function<optional<crypto::secret_text>(const sgcl::string&)> secrets() {
        return [](const sgcl::string& ak) -> optional<crypto::secret_text> {
            if (ak.as_string_view() == "AKIAIOSFODNN7EXAMPLE") {
                return crypto::secret_text("wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY");
            }
            return nullopt;
        };
    }

    std::string run(const std::string& cmd) {
        return test_helpers::output_of(cmd);
    }
}

TEST(SigV4, AwsGetObjectWithRange) {
    http::request r("GET", "https://examplebucket.s3.amazonaws.com/test.txt");
    r.set_header("Range", "bytes=0-9");
    sigv4::sign(r, example(), at_2013());
    EXPECT_EQ(str(r.header("Authorization")),
              "AWS4-HMAC-SHA256 Credential=AKIAIOSFODNN7EXAMPLE/20130524/us-east-1/s3/aws4_request, "
              "SignedHeaders=host;range;x-amz-content-sha256;x-amz-date, Signature=f0e8bdb87c964420e857bd35b5d6ed310bd44f0170aba48dd91039c6036bdb41");
    EXPECT_EQ(str(r.header("X-Amz-Date")), "20130524T000000Z");
    EXPECT_EQ(str(r.header("X-Amz-Content-Sha256")), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

TEST(SigV4, AwsPutObject) {
    http::request r("PUT", "https://examplebucket.s3.amazonaws.com/test$file.text");
    r.set_header("Date", "Fri, 24 May 2013 00:00:00 GMT");
    r.set_header("x-amz-storage-class", "REDUCED_REDUNDANCY");
    r.set_body(sgcl::string("Welcome to Amazon S3."));
    sigv4::sign(r, example(), at_2013());
    EXPECT_EQ(str(r.header("X-Amz-Content-Sha256")), "44ce7dd67c959e0d3524ffac1771dfbba87d2b6b4b4e99e42034a8b803f8b072");
    EXPECT_EQ(signature(r), "98ad721746da40c64f1a55b78f14c238d841ea1380cd77a1b5971af0ece108bd");
    EXPECT_NE(str(r.header("Authorization")).find("SignedHeaders=date;host;x-amz-content-sha256;x-amz-date;x-amz-storage-class,"), std::string::npos);
}

TEST(SigV4, AwsBucketQueries) {
    http::request lifecycle("GET", "https://examplebucket.s3.amazonaws.com/?lifecycle");
    sigv4::sign(lifecycle, example(), at_2013());
    EXPECT_EQ(signature(lifecycle), "fea454ca298b7da1c68078a5d1bdbfbbe0d65c699e0f91ac7a200a0136783543");
    http::request listing("GET", "https://examplebucket.s3.amazonaws.com/?max-keys=2&prefix=J");
    sigv4::sign(listing, example(), at_2013());
    EXPECT_EQ(signature(listing), "34b48302e7b5fa45bde8084f4b7868a86f0a534bc59db6670ed5711ef69dc6f7");
}

TEST(SigV4, AwsChunkedUpload) {
    http::request r("PUT", "https://s3.amazonaws.com/examplebucket/chunkObject.txt");
    r.set_header("x-amz-storage-class", "REDUCED_REDUNDANCY");
    r.set_header("Content-Encoding", "aws-chunked");
    r.set_header("x-amz-decoded-content-length", "66560");
    r.set_header("Content-Length", "66824");
    r.set_header("X-Amz-Content-Sha256", sgcl::string(sigv4::streaming_payload_hash));
    sigv4::sign(r, example(), at_2013());
    EXPECT_EQ(signature(r), "4f232c4386841ef735655705268965c44a0e4690baa4adea153f7db9fa80a0a9");
    EXPECT_EQ(sigv4::chunked_length(66560), 66824u);
    EXPECT_EQ(sigv4::chunked_length(0), 86u);
    EXPECT_EQ(sigv4::chunked_length(65536), 65626u + 86u);
    // the body of 66560 'a's, its three chunks signed as the documentation shows
    auto dir = sgcl_test::temp_root() / ("sgcl-sigv4-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    std::string path = (dir / "a.bin").string();
    ASSERT_TRUE(io::write_file(sgcl::string(path), sgcl::string(std::string(66560, 'a'))));
    io::reader file = io::open(sgcl::string(path)).value();
    auto encoded = sigv4::chunked_writer(file, sigv4::signature_of(r), example(), at_2013()).read_all();
    ASSERT_TRUE(encoded);
    std::string body(reinterpret_cast<const char*>(encoded->data()), encoded->size());
    EXPECT_EQ(body.size(), 66824u);
    EXPECT_EQ(body.rfind("10000;chunk-signature=ad80c730a21e5b8d04586a2213dd63b9a0e99e0e2307b0ade35a65485a288648\r\n", 0), 0u);
    EXPECT_NE(body.find("\r\n400;chunk-signature=0055627c9e194cb4542bae2aa5492e3c1575bbb81b612b7d234b86a503ef5497\r\n"), std::string::npos);
    EXPECT_EQ(body.substr(body.size() - 86), "0;chunk-signature=b6c6ea8a5354eaf15b3cb7646744f4275b71ea724fed81ceb9323e279d449df9\r\n\r\n");
    // read back by the server's side: the 66560 bytes, every chunk verified
    auto req = received(r, body);
    auto v = sigv4::verify(req, secrets(), at_2013());
    ASSERT_TRUE(v) << str(v.error().message());
    EXPECT_EQ(str(v->payload_hash), "STREAMING-AWS4-HMAC-SHA256-PAYLOAD");
    auto back = sigv4::chunked_reader(req.body(), *v, "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY").read_all();
    ASSERT_TRUE(back) << str(back.error().message());
    EXPECT_EQ(back->size(), 66560u);
    // a byte of data changed, a signature changed, the final chunk cut: refused
    for (auto tamper : {size_t(200), body.find("0055627c") + 3, body.size() - 30}) {
        std::string bad = body;
        bad[tamper] = bad[tamper] == 'a' ? 'b' : 'a';
        auto t = received(r, bad);
        auto got = sigv4::chunked_reader(t.body(), *v, "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY").read_all();
        EXPECT_FALSE(got) << tamper;
    }
    auto cut = received(r, body.substr(0, body.size() - 86));
    EXPECT_FALSE(sigv4::chunked_reader(cut.body(), *v, "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY").read_all());
    std::filesystem::remove_all(dir);
}

// DESIGN 756: the aws-chunked reader cost a coroutine frame for every line
// it read (chunked_line, 768 B in Debug) and one for every read of its
// source (chunked_fill, 512 B), so a body coming in small pieces cost a
// frame a piece: the sigv4 harness's input of 202 bytes (25 signed chunks
// of 8 bytes, their wire of 2.4 KB read a byte at a time, the decoded body
// a byte at a time) allocated 2.6 MB of managed memory on 9f6e3518c. Now a
// chunk's header and the CRLF after its data are scanned in the buffer by
// plain functions and the source is awaited from the read's own frame: a
// piece of the source costs nothing of the reader's. Measured: n signed
// chunks of one byte (87 bytes of wire each: "1;chunk-signature=<64 hex>",
// CRLF, the byte, CRLF), the wire read from a source of this test in
// pieces of one byte and the decoded body a byte at a time, on this
// thread's executor so the meter sees it. The source's async_read is a
// coroutine, a frame a piece of the test's own, not the reader's: its cost
// a piece is measured first, the wire read through the source alone, and
// 87 of them go into the bound. The reader's own cost a chunk, what the
// bound allows past them: the read's frame (chunked_read, one a decoded
// read of one byte here), the header line and the chunk's signature as
// std::strings, the chain's string and its HMAC (SHA-256 over the chunk
// string): measured in Debug 1360 B at the peak and 2688 B allocated a
// chunk (the source's own frame 353 B a piece), 4 KB the allowance.
// Before, 87 x 512 + 2 x 768 = 46 KB more a chunk.
TEST(SigV4, AwsChunkedReaderCostsNothingAPieceOfItsSource) {
    struct PieceSource : io::mixin::reader<PieceSource> {
        using families = sgcl::families<io::family::reader>;

        std::string bytes;
        size_t at = 0;

        expected<size_t, io::error> read(span<byte> out) noexcept {
            const size_t n = std::min<size_t>({out.size(), bytes.size() - at, 1});
            std::copy_n(bytes.data() + at, n, reinterpret_cast<char*>(out.data()));
            at += n;
            return n;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            co_return read(out);
        }
    };
    struct Drain {   // the decoded body (or the wire) read a byte at a time, in one task: the bytes read
        static async::task<size_t> run(io::reader r) {
            size_t total = 0;
            sgcl::vector<byte> one(1);   // an async read keeps its buffer: a managed one, made once
            for (;;) {
                auto n = co_await r.async_read(one.as_slice());
                if (!n || *n == 0) {
                    co_return total;
                }
                total += *n;
            }
        }
    };
    sigv4::verified seed;   // the documentation's example (AwsChunkedUpload above): its seed signature and scope
    seed.region = "us-east-1";
    seed.service = "s3";
    seed.amz_date = "20130524T000000Z";
    seed.scope = "20130524/us-east-1/s3/aws4_request";
    seed.signature = "4f232c4386841ef735655705268965c44a0e4690baa4adea153f7db9fa80a0a9";
    seed.payload_hash = sgcl::string(sigv4::streaming_payload_hash);
    auto wire_of = [&](size_t n) {   // n chunks of one byte, signed
        tracked_ptr body = make_tracked<io::buffer>(sgcl::string(std::string(n, 'a')));
        auto encoded = sigv4::chunked_writer(io::reader(body), seed.signature, example(), at_2013(), 1).read_all();
        EXPECT_TRUE(encoded.has_value());
        return encoded ? std::string(reinterpret_cast<const char*>(encoded->data()), encoded->size()) : std::string();
    };
    const std::string two = wire_of(2);
    ASSERT_EQ(two.size(), sigv4::chunked_length(2, 1));
    const size_t wire_a_chunk = (two.size() - sigv4::chunked_length(0, 1)) / 2;
    EXPECT_EQ(wire_a_chunk, 87u);
    // the source's own frame a piece: the wire of 512 and 2048 chunks read through the source alone
    auto source_alone = [](const std::string& wire) {
        tracked_ptr src = make_tracked<PieceSource>();
        src->bytes = wire;
        async::executor ex;
        return ex.run(Drain::run(io::reader(src)));
    };
    const auto own = memory_linearity::measure(wire_of, source_alone, memory_linearity::Options{.n = 512, .peak_per_unit = 1e9, .allocated_per_unit = 1e9});
    if (own.skipped) {
        GTEST_SKIP() << own.reason;
    }
    const double source_a_piece = std::max(own.peak_per_unit, own.allocated_per_unit) / double(wire_a_chunk);
    std::printf("aws-chunked, the test's source alone: %.0f B a piece of one byte\n", source_a_piece);
    // the reader over it: the decoded body read a byte at a time
    auto decode = [&](const std::string& wire) {
        tracked_ptr src = make_tracked<PieceSource>();
        src->bytes = wire;
        async::executor ex;
        return ex.run(Drain::run(sigv4::chunked_reader(io::reader(src), seed, "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY")));
    };
    ASSERT_EQ(decode(wire_of(3)), 3u);
    const double allowed = double(wire_a_chunk) * source_a_piece + 4096;
    const auto r = memory_linearity::measure(wire_of, decode, memory_linearity::Options{.n = 512, .peak_per_unit = allowed, .allocated_per_unit = allowed});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("aws-chunked, a chunk of one byte over pieces of one byte: %s (the reader's own: %.0f B peak, %.0f B allocated a chunk)\n", r.describe().c_str(),
                r.peak_per_unit - double(wire_a_chunk) * source_a_piece, r.allocated_per_unit - double(wire_a_chunk) * source_a_piece);
    EXPECT_TRUE(r.ok) << r.describe();
}

// DESIGN 756: a read of the aws-chunked reader ended at every chunk's end,
// so the decoded body cost a read, a coroutine frame of the reader, for
// every chunk whatever the size of the read: unsigned chunks of one byte
// ("1\r\na\r\n", 6 bytes of wire) cost a frame for every 6 bytes of input
// (the sigv4 harness: 100 KB of them 68 MB at the peak, with ASan). Now a
// read gives the bytes of every chunk in the buffer, up to its size, and
// awaits the source only while it has given nothing. Measured: n chunks of
// one byte, the decoded body read in reads of 4096 bytes on this thread's
// executor, the wire given (1) whole, in pieces of 16 KiB, and (2) a byte
// at a time. The source's own frame a piece is the test's, measured first
// through the source alone and taken into the bound. Measured in Debug: (1)
// the reader's own 0.2 B a chunk (a read's frame, 1360 B, over the 4096
// chunks a read covers), 64 B allowed; (2) a read ends where the source's
// bytes end, so a read a chunk: the reader's own 1360 B a chunk (one
// read's frame), the source's 2119 B (six pieces), 2048 B allowed past the
// source's (a read's frame a chunk). On 6627a7525 (1) cost a read, a frame,
// a chunk as (2) does: 2047.6 B a chunk; (2) 2048 B.
TEST(SigV4, AwsChunkedReaderCostsNothingAChunkOfOneByte) {
    struct PieceSource : io::mixin::reader<PieceSource> {
        using families = sgcl::families<io::family::reader>;

        std::string bytes;
        size_t at = 0;
        size_t step = 1;

        expected<size_t, io::error> read(span<byte> out) noexcept {
            const size_t n = std::min<size_t>({out.size(), bytes.size() - at, step});
            std::copy_n(bytes.data() + at, n, reinterpret_cast<char*>(out.data()));
            at += n;
            return n;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            co_return read(out);
        }
    };
    struct Drain {   // everything a reader gives, in reads of 4096 bytes, in one task: the bytes read
        static async::task<size_t> run(io::reader r) {
            size_t total = 0;
            sgcl::vector<byte> buf(4096);   // an async read keeps its buffer: a managed one, made once
            for (;;) {
                auto n = co_await r.async_read(buf.as_slice());
                if (!n || *n == 0) {
                    co_return total;
                }
                total += *n;
            }
        }
    };
    sigv4::verified seed;
    seed.region = "us-east-1";
    seed.service = "s3";
    seed.amz_date = "20130524T000000Z";
    seed.scope = "20130524/us-east-1/s3/aws4_request";
    seed.payload_hash = sgcl::string(sigv4::streaming_unsigned_trailer_payload_hash);
    auto wire_of = [](size_t n) {   // n unsigned chunks of one byte, the last chunk and the empty line
        std::string w;
        for (size_t i = 0; i < n; ++i) {
            w += "1\r\na\r\n";
        }
        return w + "0\r\n\r\n";
    };
    for (size_t step : {size_t(16384), size_t(1)}) {
        auto source_alone = [step](const std::string& wire) {
            tracked_ptr src = make_tracked<PieceSource>();
            src->bytes = wire;
            src->step = step;
            async::executor ex;
            return ex.run(Drain::run(io::reader(src)));
        };
        auto decode = [&seed, step](const std::string& wire) {
            tracked_ptr src = make_tracked<PieceSource>();
            src->bytes = wire;
            src->step = step;
            async::executor ex;
            return ex.run(Drain::run(sigv4::chunked_reader(io::reader(src), seed, "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY")));
        };
        ASSERT_EQ(decode(wire_of(5000)), 5000u) << step;
        const auto own = memory_linearity::measure(wire_of, source_alone, memory_linearity::Options{.n = 4096, .peak_per_unit = 1e9, .allocated_per_unit = 1e9});
        if (own.skipped) {
            GTEST_SKIP() << own.reason;
        }
        const double source_a_chunk = std::max(own.peak_per_unit, own.allocated_per_unit);
        const double allowed = source_a_chunk + (step == 1 ? 2048 : 64);
        const auto r = memory_linearity::measure(wire_of, decode, memory_linearity::Options{.n = 4096, .peak_per_unit = allowed, .allocated_per_unit = allowed});
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        std::printf("aws-chunked, chunks of one byte, the wire in pieces of %zu: the source alone %.1f B a chunk; %s (the reader's own: %.1f B peak, %.1f B allocated a chunk)\n", step,
                    source_a_chunk, r.describe().c_str(), r.peak_per_unit - source_a_chunk, r.allocated_per_unit - source_a_chunk);
        EXPECT_TRUE(r.ok) << r.describe();
    }
}

// A read gives every chunk in the buffer up to its size (DESIGN 756): the
// bytes of several chunks in one read, a chunk cut by the read's size, a
// chunk whose CRLF has not come left to the next read, and an error met
// after a read gave bytes answered by the next read (then "already
// failed"). Unsigned chunks, the wire whole in one io::buffer.
TEST(SigV4, AwsChunkedReadCoversTheBufferedChunks) {
    sigv4::verified seed;
    seed.region = "us-east-1";
    seed.service = "s3";
    seed.amz_date = "20130524T000000Z";
    seed.scope = "20130524/us-east-1/s3/aws4_request";
    seed.payload_hash = sgcl::string(sigv4::streaming_unsigned_trailer_payload_hash);
    // the answers of reads of `size` until the end or two errors
    auto reads = [&](const std::string& wire, size_t size) {
        tracked_ptr body = make_tracked<io::buffer>(sgcl::string(wire));
        io::reader r = sigv4::chunked_reader(io::reader(body), seed, "unused");
        std::string out;
        std::string buf(size, '\0');
        for (int errors = 0; errors < 2;) {
            auto n = r.read(span<byte>(reinterpret_cast<byte*>(buf.data()), buf.size()));
            if (!n) {
                out += "[" + str(n.error().message()) + "]";
                ++errors;
                continue;
            }
            if (*n == 0) {
                return out + "[end]";
            }
            out += "<" + buf.substr(0, *n) + ">";
        }
        return out;
    };
    const std::string three = "1\r\na\r\n2\r\nbc\r\n3\r\ndef\r\n0\r\n\r\n";
    EXPECT_EQ(reads(three, 4096), "<abcdef>[end]");
    EXPECT_EQ(reads(three, 4), "<abcd><ef>[end]");
    EXPECT_EQ(reads(three, 1), "<a><b><c><d><e><f>[end]");
    EXPECT_EQ(reads("1\r\na\r\n2\r\nbc\r\nzz\r\n", 4096),
              "<abc>[aws-chunked a malformed chunk size: Bad message][aws-chunked the body has already failed: Bad message]");
    EXPECT_EQ(reads("1\r\na\r\n2\r\nbc", 4096),
              "<a>[aws-chunked the body ended inside a line: Bad message][aws-chunked the body has already failed: Bad message]");
    EXPECT_EQ(reads("1\r\na\r\n2\r\nbcX\r\n0\r\n\r\n", 4096),
              "<a>[aws-chunked chunk data not followed by CRLF: Bad message][aws-chunked the body has already failed: Bad message]");
}

// The chunked reader and writer read into the caller's memory (DESIGN 833,
// 834): an empty span answers 0 and moves nothing, neither the wire nor the
// chunk's state; a stack array larger than the body takes what there is;
// the writer's encoding read into a stack array of 100, in pieces, is the
// encoding read_all gives
TEST(SigV4, AwsChunkedReadsIntoTheCallersMemory) {
    sigv4::verified seed;
    seed.region = "us-east-1";
    seed.service = "s3";
    seed.amz_date = "20130524T000000Z";
    seed.scope = "20130524/us-east-1/s3/aws4_request";
    seed.payload_hash = sgcl::string(sigv4::streaming_unsigned_trailer_payload_hash);
    tracked_ptr wire = make_tracked<io::buffer>(sgcl::string("1\r\na\r\n2\r\nbc\r\n0\r\n\r\n"));
    io::reader r = sigv4::chunked_reader(io::reader(wire), seed, "unused");
    byte none[1];
    EXPECT_EQ(value_of(r.read(span<byte>(none).first(0))), 0u);
    byte stack[64];
    std::string got;
    for (;;) {
        auto n = r.read(span<byte>(stack));
        ASSERT_TRUE(n) << str(n.error().message());
        if (*n == 0) {
            break;
        }
        got.append(reinterpret_cast<const char*>(stack), *n);
    }
    EXPECT_EQ(got, "abc");
    EXPECT_EQ(value_of(r.read(span<byte>(none).first(0))), 0u);   // after the end
    http::request q("PUT", "https://s3.amazonaws.com/examplebucket/chunkObject.txt");
    q.set_header("X-Amz-Content-Sha256", sgcl::string(sigv4::streaming_payload_hash));
    sigv4::sign(q, example(), at_2013());
    auto encode = [&] {
        tracked_ptr body = make_tracked<io::buffer>(sgcl::string(std::string(3000, 'a')));
        return sigv4::chunked_writer(io::reader(body), sigv4::signature_of(q), example(), at_2013());
    };
    auto whole = encode().read_all();
    ASSERT_TRUE(whole);
    io::reader w = encode();
    EXPECT_EQ(value_of(w.read(span<byte>(none).first(0))), 0u);
    byte piece[100];
    std::string pieces;
    for (;;) {
        auto n = w.read(span<byte>(piece));
        ASSERT_TRUE(n) << str(n.error().message());
        if (*n == 0) {
            break;
        }
        pieces.append(reinterpret_cast<const char*>(piece), *n);
    }
    EXPECT_EQ(pieces, std::string(reinterpret_cast<const char*>(whole->data()), whole->size()));
}

// A line of aws-chunked is at most 8 KB, 8192 bytes before its CRLF, however
// its bytes come (RULES 7: streaming == one-shot, any chunking). Before, the
// reader refused a line only when more than 8192 bytes were gathered without
// a CRLF: a chunk's header line of 8193 bytes read in one piece passed (the
// whole line and its CRLF in the empty buffer of 16 KiB), the same given in
// pieces was refused, and one of 8192 bytes given a byte at a time was
// refused. The lines: an unsigned chunk's header, its size and an extension
// ("1;xxx..."), of 8192 and 8193 bytes, then the byte of data, the last chunk
// and the empty line.
TEST(SigV4, AwsChunkedLineLimitHoldsHoweverTheBytesCome) {
    struct PieceSource : io::mixin::reader<PieceSource> {
        using families = sgcl::families<io::family::reader>;

        std::string bytes;
        size_t at = 0;
        size_t step = 1;

        expected<size_t, io::error> read(span<byte> out) noexcept {
            const size_t n = std::min<size_t>({out.size(), bytes.size() - at, step});
            std::copy_n(bytes.data() + at, n, reinterpret_cast<char*>(out.data()));
            at += n;
            return n;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            co_return read(out);
        }
    };
    sigv4::verified seed;
    seed.region = "us-east-1";
    seed.service = "s3";
    seed.amz_date = "20130524T000000Z";
    seed.scope = "20130524/us-east-1/s3/aws4_request";
    seed.payload_hash = sgcl::string(sigv4::streaming_unsigned_trailer_payload_hash);
    auto wire = [](size_t line) {
        return "1;" + std::string(line - 2, 'x') + "\r\na\r\n0\r\n\r\n";
    };
    // the answer: the decoded body, or the error's text
    auto answer = [&](const std::string& bytes, size_t step) {
        tracked_ptr src = make_tracked<PieceSource>();
        src->bytes = bytes;
        src->step = step;
        auto got = sigv4::chunked_reader(io::reader(src), seed, "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY").read_all();
        return got ? "body " + std::string(reinterpret_cast<const char*>(got->data()), got->size()) : "error " + str(got.error().message());
    };
    for (size_t line : {size_t(8192), size_t(8193)}) {
        const std::string w = wire(line);
        const std::string whole = answer(w, w.size());
        if (line == 8192) {
            EXPECT_EQ(whole, "body a");
        } else {
            EXPECT_NE(whole.find("error"), std::string::npos) << whole.substr(0, 80);
            EXPECT_NE(whole.find("a line past 8 KB"), std::string::npos) << whole.substr(0, 80);
        }
        for (size_t step : {size_t(1), size_t(2), size_t(7), size_t(4096), size_t(8192), size_t(8193), size_t(8194)}) {
            EXPECT_EQ(answer(w, step), whole) << line << " in pieces of " << step;
        }
    }
}

TEST(SigV4, AwsPresignedGet) {
    auto url = sigv4::presign("GET", "https://examplebucket.s3.amazonaws.com/test.txt", example(), 24 * hour, at_2013());
    std::string u = str(url);
    EXPECT_EQ(u.substr(u.size() - 64), "aeeed9bbccd4d02ee5c0109b86d86835f995330da4c265957d157751f604d404");
    EXPECT_NE(u.find("X-Amz-Credential=AKIAIOSFODNN7EXAMPLE%2F20130524%2Fus-east-1%2Fs3%2Faws4_request"), std::string::npos);
    EXPECT_NE(u.find("X-Amz-Expires=86400"), std::string::npos);
    // 1 s .. 7 days, both ends taken; outside them invalid_argument (module
    // review D6: clamped without a word on the old code). An URL that does
    // not parse given back
    EXPECT_NE(str(sigv4::presign("GET", "https://e.example/x", example(), 7 * 24 * hour, at_2013())).find("X-Amz-Expires=604800"), std::string::npos);
    EXPECT_NE(str(sigv4::presign("GET", "https://e.example/x", example(), second, at_2013())).find("X-Amz-Expires=1&"), std::string::npos);
    for (duration bad : {duration::zero(), 999 * millisecond, 7 * 24 * hour + second, 30 * 24 * hour, -second}) {
        EXPECT_THROW((void)sigv4::presign("GET", "https://e.example/x", example(), bad, at_2013()), std::invalid_argument) << bad.milliseconds();
    }
    try {
        (void)sigv4::presign("GET", "not a url", example(), duration::zero(), at_2013());
        ADD_FAILURE() << "an expiry of 0 s was taken";
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "sigv4::presign: expires outside 1 s .. 7 days");
    }
    EXPECT_EQ(str(sigv4::presign("GET", "not a url", example(), hour, at_2013())), "not a url");
    // a session token goes in the query, and is signed
    auto c = example();
    c.session_token = "token/with+chars";
    EXPECT_NE(str(sigv4::presign("GET", "https://e.example/x", c, hour, at_2013())).find("X-Amz-Security-Token=token%2Fwith%2Bchars"), std::string::npos);
}

TEST(SigV4, IamSigningKeyAndAnotherService) {
    auto k = sigv4::signing_key("wJalrXUtnFEMI/K7MDENG+bPxRfiCYEXAMPLEKEY", time::datetime::from_unix(1440938160, time::zone::utc()), "us-east-1", "iam");
    EXPECT_EQ(str(encoding::hex::encode(k.bytes())), "c4afb1cc5771d871763a393e44b703571b55cc28424d1a5e86da6ed3c154a4b9");
    http::request r("GET", "https://iam.amazonaws.com/?Action=ListUsers&Version=2010-05-08");
    r.set_header("Content-Type", "application/x-www-form-urlencoded; charset=utf-8");
    sigv4::credentials c;
    c.access_key = "AKIDEXAMPLE";
    c.secret_key = "wJalrXUtnFEMI/K7MDENG+bPxRfiCYEXAMPLEKEY";
    sigv4::options o;
    o.region = "us-east-1";
    o.service = "iam";
    o.time = time::datetime::from_unix(1440938160, time::zone::utc());   // 20150830T123600Z
    sigv4::sign(r, c, o);
    EXPECT_EQ(str(r.header("Authorization")),
              "AWS4-HMAC-SHA256 Credential=AKIDEXAMPLE/20150830/us-east-1/iam/aws4_request, SignedHeaders=content-type;host;x-amz-date, "
              "Signature=5d672d79c15b13162d9279b0855cfba6789a8edb4c82c400e06b5924a6f2b5d7");
    EXPECT_TRUE(r.header("X-Amz-Content-Sha256").empty());
}

// A shell argument in single quotes, a quote inside written '\''
static std::string quoted_arg(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    return out + "'";
}

// A signer written apart (Python's hmac and hashlib) agrees on keys and
// queries of every kind of character
TEST(SigV4, PythonSignerAgrees) {
    if (!test_helpers::have_tool("python3")) {
        GTEST_SKIP() << "no python3";
    }
    std::string script = (source_root() / "tests/net/s3/python/sigv4.py").string();
    struct Case {
        const char* url;
        const char* service;
    } cases[] = {{"https://b.s3.amazonaws.com/a%20b/c+d/%C4%85%C5%BC.txt?x=1&a=b%20c&a=a&empty=&flag", "s3"},
                 {"https://b.s3.amazonaws.com/~tilde/_under-score.dot?prefix=a%2Fb&list-type=2", "s3"},
                 {"https://b.s3.amazonaws.com/!$&'()*,;=:@", "s3"},
                 {"https://dynamodb.eu-west-1.amazonaws.com/path%20with/space?b=2&a=1", "dynamodb"},
                 {"http://127.0.0.1:9000/bucket/key?uploads", "s3"}};
    for (auto& k : cases) {
        http::request r("PUT", k.url);
        r.set_header("X-Amz-Meta-Note", "  spaced   value  ");
        r.set_header("Content-Type", "text/plain");
        r.set_body(sgcl::string("body"));
        auto o = at_2013("eu-west-1", k.service);
        sigv4::sign(r, example(), o);
        std::string payload = k.service == std::string("s3") ? str(r.header("X-Amz-Content-Sha256")) : "230d8358dc8e8890b4c58deeb62912ee2f20357ae92a5cc861b98e68fe31acb5";
        std::string cmd = "python3 -I " + script + " sign 'wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY' AKIAIOSFODNN7EXAMPLE eu-west-1 " + k.service + " 20130524T000000Z PUT " +
                          quoted_arg(str(r.url().to_string())) + " " + payload + " 'x-amz-meta-note:  spaced   value  ' 'content-type:text/plain' 'x-amz-date:20130524T000000Z'";
        if (k.service == std::string("s3")) {
            cmd += " 'x-amz-content-sha256:" + payload + "'";
        }
        EXPECT_EQ(run(cmd), str(r.header("Authorization")) + "\n") << k.url;
    }
}

// A session token signed: the signer written apart, given the token as the
// field it is on the wire, agrees, for tokens of every character the
// query's or the field's encoding touches; a program's plain
// X-Amz-Security-Token is replaced by the secret one, signed once; the
// request verifies as a server receives it. And a URL presigned with a
// token: the signer written apart, given the same query, gives the same
// X-Amz-Signature (its form reproduces the AWS documentation's presigned
// GET, by hand: aeeed9bb...), the token's pair in its sorted place; the URL
// verifies (DESIGN 1347: the token kept out of every freed block on the
// way, tests/crypto/net_secrets_freed.cpp)
TEST(SigV4, PythonSignerAgreesWithASessionToken) {
    if (!test_helpers::have_tool("python3")) {
        GTEST_SKIP() << "no python3";
    }
    const std::string script = (source_root() / "tests/net/s3/python/sigv4.py").string();
    const std::string tokens[] = {"tok", "IQoJb3JpZ2luX2VjEOn//////////wEaCXVzLWVhc3QtMSJHMEUCIQ+abc=", std::string(700, 'Z') + "/+=",
                                  "a b", "0", "~-._"};
    for (const std::string& token : tokens) {
        auto c = example();
        c.session_token = crypto::secret_text(token);
        http::request r("PUT", "https://b.s3.amazonaws.com/k?x=1");
        r.set_header("X-Amz-Security-Token", "plain-and-replaced");
        r.set_header("X-Amz-Meta-Note", "n");
        r.set_body(sgcl::string("body"));
        sigv4::sign(r, c, at_2013());
        EXPECT_EQ(str(r.header("X-Amz-Security-Token")), "plain-and-replaced");   // the program's field stays the program's
        const std::string payload = str(r.header("X-Amz-Content-Sha256"));
        std::string cmd = "python3 -I " + script + " sign 'wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY' AKIAIOSFODNN7EXAMPLE us-east-1 s3 20130524T000000Z PUT " +
                          quoted_arg(str(r.url().to_string())) + " " + payload + " 'x-amz-meta-note:n' 'x-amz-date:20130524T000000Z' 'x-amz-content-sha256:" +
                          payload + "' " + quoted_arg("x-amz-security-token:" + token);
        EXPECT_EQ(run(cmd), str(r.header("Authorization")) + "\n") << token;
        auto got = received(r, "body");
        got.headers().set("X-Amz-Security-Token", sgcl::string(token));   // what went: the secret one alone
        auto v = sigv4::verify(got, secrets(), at_2013());
        EXPECT_TRUE(v) << token << ": " << (v ? "" : str(v.error().message()));
    }
    const char* urls[] = {"https://examplebucket.s3.amazonaws.com/test.txt", "https://examplebucket.s3.amazonaws.com/a%20b?z=1&a=2&X-Amz-Z=9",
                          "https://examplebucket.s3.amazonaws.com/k?X-Amz-Security-Token=mm"};
    for (const char* url : urls) {
        for (const std::string& token : tokens) {
            auto c = example();
            c.session_token = crypto::secret_text(token);
            const std::string signed_url = str(sigv4::presign("GET", sgcl::string(url), c, std::chrono::seconds(86400), at_2013()));
            const auto at = signed_url.find("&X-Amz-Signature=");
            ASSERT_NE(at, std::string::npos) << signed_url;
            const std::string want = run("python3 -I " + script + " presign 'wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY' AKIAIOSFODNN7EXAMPLE us-east-1 s3 20130524T000000Z GET " +
                                         quoted_arg(url) + " 86400 " + quoted_arg(token));
            EXPECT_EQ(signed_url.substr(at + 17) + "\n", want) << url << " " << token;
            if (std::string_view(url).find("X-Amz-Security-Token") != std::string_view::npos) {
                continue;   // two tokens in the query: the order's case, no request a verifier takes
            }
            auto u = net::url::parse(sgcl::string(signed_url)).value();
            auto req = http::test_request("GET", u.request_target());
            req.set_header("Host", u.host());
            auto v = sigv4::verify(req, secrets(), at_2013());
            EXPECT_TRUE(v) << url << " " << token << ": " << (v ? "" : str(v.error().message()));
        }
    }
}

TEST(SigV4, VerifyHeaders) {
    http::request r("PUT", "https://examplebucket.s3.amazonaws.com/a%20b.txt?partNumber=1&uploadId=x%2By");
    r.set_body(sgcl::string("data"));
    sigv4::sign(r, example(), at_2013());
    auto ok = sigv4::verify(received(r, "data"), secrets(), at_2013());
    ASSERT_TRUE(ok) << str(ok.error().message());
    EXPECT_EQ(str(ok->access_key), "AKIAIOSFODNN7EXAMPLE");
    EXPECT_EQ(str(ok->region), "us-east-1");
    EXPECT_EQ(str(ok->service), "s3");
    EXPECT_EQ(str(ok->scope), "20130524/us-east-1/s3/aws4_request");
    EXPECT_FALSE(ok->presigned);
    EXPECT_EQ(ok->time.unix_seconds(), 1369353600);
    auto why = [](const expected<sigv4::verified, io::error>& v) {
        EXPECT_FALSE(v);
        if (v) {
            return std::string();
        }
        EXPECT_EQ(v.error().code(), net::errc::sigv4_rejected);
        return str(v.error().message());
    };
    // an unknown key, another secret, region, service
    auto other = example();
    other.access_key = "AKIAOTHER";
    http::request r2("GET", "https://examplebucket.s3.amazonaws.com/x");
    sigv4::sign(r2, other, at_2013());
    EXPECT_NE(why(sigv4::verify(received(r2), secrets(), at_2013())).find("unknown access key"), std::string::npos);
    auto wrong = example();
    wrong.secret_key = "nope";
    http::request r3("GET", "https://examplebucket.s3.amazonaws.com/x");
    sigv4::sign(r3, wrong, at_2013());
    EXPECT_NE(why(sigv4::verify(received(r3), secrets(), at_2013())).find("signature does not match"), std::string::npos);
    EXPECT_NE(why(sigv4::verify(received(r), secrets(), at_2013("eu-west-1"))).find("region"), std::string::npos);
    EXPECT_NE(why(sigv4::verify(received(r), secrets(), at_2013("us-east-1", "sqs"))).find("service"), std::string::npos);
    // a verifier that names no region or service takes any
    sigv4::options any = at_2013();
    any.region = sgcl::string();
    any.service = sgcl::string();
    EXPECT_TRUE(sigv4::verify(received(r, "data"), secrets(), any));
    // a time past the skew either way
    auto later = at_2013();
    later.time = time::datetime::from_unix(1369353600 + 16 * 60, time::zone::utc());
    EXPECT_NE(why(sigv4::verify(received(r), secrets(), later)).find("skewed"), std::string::npos);
    EXPECT_TRUE(sigv4::verify(received(r), secrets(), later, 20 * minute));
    // a signed field changed, the target changed
    auto changed = received(r);
    changed.set_header("X-Amz-Date", "20130524T000001Z");
    EXPECT_FALSE(sigv4::verify(changed, secrets(), at_2013()));
    http::request moved("PUT", "https://examplebucket.s3.amazonaws.com/a%20c.txt?partNumber=1&uploadId=x%2By");
    for (auto f : r.headers()) {
        moved.set_header(f.first, f.second);
    }
    EXPECT_NE(why(sigv4::verify(received(moved), secrets(), at_2013())).find("does not match"), std::string::npos);
    // malformed Authorization fields
    for (const char* bad : {"AWS4-HMAC-SHA256", "AWS4-HMAC-SHA256 Credential=AK/20130524/us-east-1/s3/aws4_request",
                            "AWS4-HMAC-SHA256 Credential=AK/20130524/us-east-1/s3/x, SignedHeaders=host, Signature=0000000000000000000000000000000000000000000000000000000000000000",
                            "AWS4-HMAC-SHA256 Credential=AK, SignedHeaders=host, Signature=00", "AWS3 x", "AWS4-HMAC-SHA256Credential=x"}) {
        auto t = received(r2);
        t.set_header("Authorization", bad);
        EXPECT_FALSE(sigv4::verify(t, secrets(), at_2013())) << bad;
    }
    // no signature at all
    EXPECT_NE(why(sigv4::verify(http::test_request("GET", "/x"), secrets(), at_2013())).find("no signature"), std::string::npos);
    // Host not signed: refused
    auto nohost = received(r2);
    std::string a = str(nohost.header("Authorization"));
    a.replace(a.find("SignedHeaders=host;"), 19, "SignedHeaders=");
    nohost.set_header("Authorization", sgcl::string(a));
    EXPECT_FALSE(sigv4::verify(nohost, secrets(), at_2013()));
}

TEST(SigV4, VerifyPresigned) {
    auto url = sigv4::presign("GET", "https://examplebucket.s3.amazonaws.com/a%20b.txt?versionId=v1", example(), hour, at_2013());
    auto parsed = net::url::parse(url).value();
    auto req = http::test_request("GET", parsed.request_target());
    req.set_header("Host", parsed.host());
    auto v = sigv4::verify(req, secrets(), at_2013());
    ASSERT_TRUE(v) << str(v.error().message());
    EXPECT_TRUE(v->presigned);
    EXPECT_EQ(str(v->payload_hash), "UNSIGNED-PAYLOAD");
    // expired, a parameter changed, another host
    auto late = at_2013();
    late.time = time::datetime::from_unix(1369353600 + 3601, time::zone::utc());
    auto e = sigv4::verify(req, secrets(), late);
    ASSERT_FALSE(e);
    EXPECT_NE(str(e.error().message()).find("expired"), std::string::npos);
    std::string target = str(parsed.request_target());
    auto tampered = http::test_request("GET", sgcl::string(target.replace(target.find("versionId=v1"), 12, "versionId=v2")));
    tampered.set_header("Host", parsed.host());
    EXPECT_FALSE(sigv4::verify(tampered, secrets(), at_2013()));
    auto host = http::test_request("GET", parsed.request_target());
    host.set_header("Host", "evil.example");
    EXPECT_FALSE(sigv4::verify(host, secrets(), at_2013()));
    // malformed: an expiry past 7 days, not a number
    for (const char* q : {"X-Amz-Expires=604801", "X-Amz-Expires=x"}) {
        std::string t = str(parsed.request_target());
        size_t at = t.find("X-Amz-Expires=3600");
        t.replace(at, 18, q);
        auto m = http::test_request("GET", sgcl::string(t));
        m.set_header("Host", parsed.host());
        EXPECT_FALSE(sigv4::verify(m, secrets(), at_2013())) << q;
    }
}

TEST(SigV4, AnEmptySecretIsAnUnknownAccessKey) {
    // an empty secret is a valid HMAC key: a lookup that hands one out (a
    // key zeroed by its holder's close(), one configured empty) must not
    // let a request signed with "" pass (module review C1). Both forms:
    // the Authorization field and a presigned URL
    auto blank = example();
    blank.secret_key = "";
    auto empty_lookup = function<optional<crypto::secret_text>(const sgcl::string&)>(
        [](const sgcl::string&) -> optional<crypto::secret_text> { return crypto::secret_text(""); });
    http::request r("GET", "https://examplebucket.s3.amazonaws.com/x");
    sigv4::sign(r, blank, at_2013());
    auto v = sigv4::verify(received(r), empty_lookup, at_2013());
    ASSERT_FALSE(v);
    EXPECT_EQ(v.error().code(), net::errc::sigv4_rejected);
    EXPECT_NE(str(v.error().message()).find("unknown access key"), std::string::npos) << str(v.error().message());
    auto url = net::url::parse(sigv4::presign("GET", "https://examplebucket.s3.amazonaws.com/x", blank, hour, at_2013())).value();
    auto p = http::test_request("GET", url.request_target());
    p.set_header("Host", url.host());
    auto pv = sigv4::verify(p, empty_lookup, at_2013());
    ASSERT_FALSE(pv);
    EXPECT_NE(str(pv.error().message()).find("unknown access key"), std::string::npos);
    // a default-constructed secret is empty too
    auto none_lookup = function<optional<crypto::secret_text>(const sgcl::string&)>(
        [](const sgcl::string&) -> optional<crypto::secret_text> { return crypto::secret_text(); });
    EXPECT_FALSE(sigv4::verify(received(r), none_lookup, at_2013()));
}

TEST(SigV4, CredentialsFromTheEnvironment) {
    ::unsetenv("AWS_ACCESS_KEY_ID");
    EXPECT_FALSE(sigv4::credentials::from_environment());
    ::setenv("AWS_ACCESS_KEY_ID", "AKIDENV", 1);
    ::setenv("AWS_SECRET_ACCESS_KEY", "secret", 1);
    ::setenv("AWS_SESSION_TOKEN", "tok", 1);
    auto c = sigv4::credentials::from_environment();
    ASSERT_TRUE(c);
    EXPECT_EQ(str(c->access_key), "AKIDENV");
    EXPECT_TRUE(c->session_token.equals("tok"));
    EXPECT_TRUE(c->secret_key.equals("secret"));
    ::unsetenv("AWS_ACCESS_KEY_ID");
    ::unsetenv("AWS_SECRET_ACCESS_KEY");
    ::unsetenv("AWS_SESSION_TOKEN");
    // a signature of a session token signs it, set as a secret field
    // (DESIGN 1347): headers() and header() never show it
    http::request r("GET", "https://b.s3.amazonaws.com/x");
    sigv4::sign(r, *c, at_2013());
    EXPECT_TRUE(r.secret_header("X-Amz-Security-Token").equals("tok"));
    EXPECT_EQ(str(r.header("X-Amz-Security-Token")), "");
    EXPECT_FALSE(r.headers().contains("X-Amz-Security-Token"));
    EXPECT_NE(str(r.header("Authorization")).find("x-amz-security-token"), std::string::npos);
    // a request whose URL does not parse is left as it is
    http::request broken("GET", "::not a url");
    sigv4::sign(broken, *c, at_2013());
    EXPECT_TRUE(broken.header("Authorization").empty());
}

// The audit's finding net-mail-cloud 2 (DESIGN 540): every x-amz-* field of a
// request is among the signed ones (AWS: HeadersNotSigned), by the
// Authorization field and by a presigned URL; CloudFront's X-Amz-Cf-Id and
// a presigned request's X-Amz-Content-Sha256 alone may come unsigned
TEST(SigV4Audit, UnsignedAmzFieldsRefused) {
    auto why = [](const expected<sigv4::verified, io::error>& v) {
        EXPECT_FALSE(v);
        return v ? std::string("accepted") : str(v.error().message());
    };
    http::request r("PUT", "https://examplebucket.s3.amazonaws.com/dst");
    r.set_header("x-amz-meta-a", "1");
    sigv4::sign(r, example(), at_2013());
    ASSERT_TRUE(sigv4::verify(received(r), secrets(), at_2013()));
    for (const char* field : {"x-amz-copy-source", "X-Amz-Meta-B", "x-amz-server-side-encryption-customer-key", "x-amz-"}) {
        auto added = received(r);
        added.set_header(sgcl::string(field), "v");
        EXPECT_NE(why(sigv4::verify(added, secrets(), at_2013())).find("HeadersNotSigned"), std::string::npos) << field;
    }
    // fields that only look alike are not x-amz-*, and CloudFront's
    // X-Amz-Cf-Id (added to what it forwards) is exempt: taken unsigned
    for (const char* field : {"x-amzn-trace-id", "x-amz", "content-md5", "if-match", "X-Amz-Cf-Id"}) {
        auto added = received(r);
        added.set_header(sgcl::string(field), "v");
        EXPECT_TRUE(sigv4::verify(added, secrets(), at_2013())) << field;
    }
    // presigned: X-Amz-Content-Sha256 taken unsigned, any other x-amz-* refused
    auto url = sigv4::presign("PUT", "https://examplebucket.s3.amazonaws.com/dst", example(), hour, at_2013());
    auto parsed = net::url::parse(url).value();
    auto presigned = [&] {
        auto req = http::test_request("PUT", parsed.request_target());
        req.set_header("Host", parsed.host());
        return req;
    };
    auto sha = presigned();
    sha.set_header("X-Amz-Content-Sha256", "UNSIGNED-PAYLOAD");
    EXPECT_TRUE(sigv4::verify(sha, secrets(), at_2013()));
    auto copy = presigned();
    copy.set_header("x-amz-copy-source", "/private/payroll.csv");
    EXPECT_NE(why(sigv4::verify(copy, secrets(), at_2013())).find("HeadersNotSigned"), std::string::npos);
    // by the Authorization field, a session token added after the signing
    http::request s3_put("PUT", "https://examplebucket.s3.amazonaws.com/x");
    sigv4::sign(s3_put, example(), at_2013());
    auto token = received(s3_put);
    token.set_header("X-Amz-Security-Token", "t");
    EXPECT_NE(why(sigv4::verify(token, secrets(), at_2013())).find("HeadersNotSigned"), std::string::npos);
}

// The audit's finding net-mail-cloud 9 (DESIGN 540): a service other than S3
// signs the hash of its body without sending X-Amz-Content-Sha256 (sign does
// so too); verify hashed the empty body for it, so no request of such a
// service with a body ever verified. A request made in the program verifies
// as it is: its body hashed
TEST(SigV4Audit, AnotherServiceSignsItsBody) {
    const std::string body = "Action=SendMessage&MessageBody=hello";
    http::request r("POST", "https://sqs.us-east-1.amazonaws.com/");
    r.set_header("Content-Type", "application/x-www-form-urlencoded");
    r.set_body(sgcl::string(body));
    sigv4::sign(r, example(), at_2013("us-east-1", "sqs"));
    ASSERT_TRUE(r.header("X-Amz-Content-Sha256").empty());
    auto self = sigv4::verify(r, secrets(), at_2013("us-east-1", "sqs"));
    ASSERT_TRUE(self) << str(self.error().message());
    auto digest = crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>(body.data()), body.size()));
    EXPECT_EQ(str(self->payload_hash), str(encoding::hex::encode(digest)));
    // a GET without a body, as before
    http::request list("GET", "https://sqs.us-east-1.amazonaws.com/?Action=ListQueues");
    sigv4::sign(list, example(), at_2013("us-east-1", "sqs"));
    EXPECT_TRUE(sigv4::verify(received(list), secrets(), at_2013("us-east-1", "sqs")));
}

// net-mail-cloud 9, a server's side: the body read first, its hash given as
// options::payload_hash (hex of either case); without it a request that came
// with a body is refused, its hash not known
TEST(SigV4Audit, TheBodysHashAServerRead) {
    const std::string body = "Action=SendMessage&MessageBody=hello";
    http::request r("POST", "https://sqs.us-east-1.amazonaws.com/");
    r.set_body(sgcl::string(body));
    sigv4::sign(r, example(), at_2013("us-east-1", "sqs"));
    auto o = at_2013("us-east-1", "sqs");
    auto without = sigv4::verify(received(r, body), secrets(), o);
    ASSERT_FALSE(without);
    EXPECT_NE(str(without.error().message()).find("hash unknown"), std::string::npos) << str(without.error().message());
    auto digest = crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>(body.data()), body.size()));
    o.payload_hash = encoding::hex::encode(digest);
    auto got = sigv4::verify(received(r, body), secrets(), o);
    ASSERT_TRUE(got) << str(got.error().message());
    EXPECT_EQ(str(got->payload_hash), str(o.payload_hash));
    std::string upper = str(o.payload_hash);
    for (char& ch : upper) {
        ch = char(std::toupper(uint8_t(ch)));
    }
    o.payload_hash = sgcl::string(upper);
    EXPECT_TRUE(sigv4::verify(received(r, body), secrets(), o));
    o.payload_hash = encoding::hex::encode(digest);
    // another body's hash: refused
    std::string other = "x";
    o.payload_hash = encoding::hex::encode(crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>(other.data()), other.size())));
    EXPECT_FALSE(sigv4::verify(received(r, body), secrets(), o));
    // S3 still needs the field, whatever the options say
    http::request put("PUT", "https://examplebucket.s3.amazonaws.com/k");
    put.set_body(sgcl::string("data"));
    sigv4::sign(put, example(), at_2013());
    auto plain = received(put, "data");
    plain.headers().erase("X-Amz-Content-Sha256");
    auto s3o = at_2013();
    s3o.payload_hash = encoding::hex::encode(crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>("data"), 4)));
    auto refused = sigv4::verify(plain, secrets(), s3o);
    ASSERT_FALSE(refused);
    EXPECT_NE(str(refused.error().message()).find("missing X-Amz-Content-Sha256"), std::string::npos);
}

// Review 3 of net-mail-cloud 9: a body announced by no length (an HTTP/2
// stream not ended by its HEADERS, without Content-Length) still came with
// the request: a bodiless request's signature replayed with one is refused
// without options::payload_hash, as over HTTP/1.1; a declared length 0 is
// no body
TEST(SigV4Audit, ABodyWithoutALengthCameWithTheRequest) {
    http::request list("GET", "https://sqs.us-east-1.amazonaws.com/?Action=ListQueues");
    sigv4::sign(list, example(), at_2013("us-east-1", "sqs"));
    auto replayed = received(list, "Action=DeleteQueue");
    replayed.headers().erase("Content-Length");
    http::detail::RequestAccess::impl(replayed)->content_length.reset();
    ASSERT_TRUE(http::detail::RequestAccess::impl(replayed)->body);
    auto got = sigv4::verify(replayed, secrets(), at_2013("us-east-1", "sqs"));
    ASSERT_FALSE(got);
    EXPECT_NE(str(got.error().message()).find("hash unknown"), std::string::npos) << str(got.error().message());
    // a stream that declared a length of 0 carries no body
    auto empty = received(list, "Action=DeleteQueue");
    empty.headers().erase("Content-Length");
    http::detail::RequestAccess::impl(empty)->content_length.emplace(0);
    EXPECT_TRUE(sigv4::verify(empty, secrets(), at_2013("us-east-1", "sqs")));
}

// The final review of P6b, defect 1: options::payload_hash was read only
// when the request declared no X-Amz-Content-Sha256; with the field, the
// program's hash was ignored and a request signed for body A that came with
// body B verified for a server that hashed B and gave it. A declared hash of
// its own (not UNSIGNED-PAYLOAD, not STREAMING-*) is now compared with it
TEST(SigV4Audit, TheGivenHashMeetsTheDeclaredOne) {
    auto hex_of = [](const std::string& s) {
        return encoding::hex::encode(crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size())));
    };
    const std::string a = "the body signed", b = "another body";
    http::request put("PUT", "https://examplebucket.s3.amazonaws.com/k");
    put.set_body(sgcl::string(a));
    sigv4::sign(put, example(), at_2013());
    ASSERT_EQ(str(put.header("X-Amz-Content-Sha256")), str(hex_of(a)));
    auto o = at_2013();
    o.payload_hash = hex_of(b);
    auto swapped = sigv4::verify(received(put, b), secrets(), o);
    ASSERT_FALSE(swapped);
    EXPECT_NE(str(swapped.error().message()).find("does not match"), std::string::npos) << str(swapped.error().message());
    // the body signed: verified, the hash in either case
    o.payload_hash = hex_of(a);
    EXPECT_TRUE(sigv4::verify(received(put, a), secrets(), o));
    std::string upper = str(hex_of(a));
    for (char& ch : upper) {
        ch = char(std::toupper(uint8_t(ch)));
    }
    o.payload_hash = sgcl::string(upper);
    EXPECT_TRUE(sigv4::verify(received(put, a), secrets(), o));
    // UNSIGNED-PAYLOAD declares no hash to compare: the given one is not read
    http::request open_put("PUT", "https://examplebucket.s3.amazonaws.com/k");
    open_put.set_body(sgcl::string(a));
    auto unsigned_o = at_2013();
    unsigned_o.unsigned_payload = true;
    sigv4::sign(open_put, example(), unsigned_o);
    ASSERT_EQ(str(open_put.header("X-Amz-Content-Sha256")), "UNSIGNED-PAYLOAD");
    auto vo = at_2013();
    vo.payload_hash = hex_of(b);
    EXPECT_TRUE(sigv4::verify(received(open_put, b), secrets(), vo));
}

// The derived signing key is a secret (RULES 3.17, DESIGN 760): signing_key
// gives a crypto::secret<32>, zeroed when it goes; the aws-chunked states
// hold it as optional<crypto::secret<32>> and drop it when the body ends or
// fails. The static_asserts fail to compile on the old code (array<byte, 32>)
static_assert(std::is_same_v<decltype(sigv4::signing_key(std::declval<const crypto::secret_text&>(), std::declval<const time::datetime&>(), std::declval<const sgcl::string&>(), std::declval<const sgcl::string&>())), crypto::secret<32>>);
static_assert(std::is_same_v<decltype(sigv4::detail::signing_key(std::declval<const crypto::secret_text&>(), std::string_view(), std::string_view(), std::string_view())), crypto::secret<32>>);
static_assert(std::is_same_v<decltype(sigv4::detail::ChunkedReaderState::key), optional<crypto::secret<32>>>);
static_assert(std::is_same_v<decltype(sigv4::detail::ChunkedWriterState::key), optional<crypto::secret<32>>>);
// The secrets of the module are crypto::secret_text (DESIGN 765): the
// credentials' fields, the verifier's lookup, the reader's secret_key; both
// signing_key forms cannot throw (the review of DESIGN 760, D1 and O1);
// chunked_reader and chunked_writer throw std::invalid_argument for an empty
// body, nothing else (DESIGN 782). None of this compiles on fb9ee35e0
static_assert(std::is_same_v<decltype(sigv4::credentials::secret_key), crypto::secret_text>);
static_assert(std::is_same_v<decltype(sigv4::credentials::session_token), crypto::secret_text>);
static_assert(noexcept(sigv4::signing_key(std::declval<const crypto::secret_text&>(), std::declval<const time::datetime&>(), std::declval<const sgcl::string&>(), std::declval<const sgcl::string&>())));
static_assert(noexcept(sigv4::detail::signing_key(std::declval<const crypto::secret_text&>(), std::string_view(), std::string_view(), std::string_view())));
static_assert(!noexcept(sigv4::chunked_reader(std::declval<const io::reader&>(), std::declval<const sigv4::verified&>(), std::declval<const crypto::secret_text&>())));
static_assert(!noexcept(sigv4::chunked_writer(std::declval<const io::reader&>(), std::declval<const sgcl::string&>(), std::declval<const sigv4::credentials&>(), std::declval<const sigv4::options&>())));
static_assert(std::is_same_v<decltype(&sigv4::verify), expected<sigv4::verified, io::error> (*)(const http::request&, const function<optional<crypto::secret_text>(const sgcl::string&)>&, const sigv4::options&, duration)>);

namespace {
    // Bytes of the test's own, read in pieces of at most `step`; after
    // `fail_at` bytes every read is EIO (a source that breaks half-way), or
    // with `fail_once` the one read at that point only, and the bytes from
    // there on at the reads after it (a source that recovers: what a
    // writer that re-read it would get); `reads` counts the reads
    struct Bytes {
        std::string data;
        size_t at = 0;
        size_t step = size_t(-1);
        size_t fail_at = size_t(-1);
        bool fail_once = false;
        bool failed = false;
        size_t reads = 0;
    };

    class BytesReader : public io::mixin::reader<BytesReader> {
    public:
        using families = sgcl::families<io::family::reader>;

    public:
        explicit BytesReader(tracked_ptr<Bytes> b) noexcept
        : _b(std::move(b)) {
        }

        expected<size_t, io::error> read(span<byte> out) noexcept {
            ++_b->reads;
            if (_b->at >= _b->fail_at && !(_b->fail_once && _b->failed)) {
                _b->failed = true;
                return unexpected(io::error(error_code(EIO, std::system_category()), "read"));
            }
            size_t k = std::min({out.size(), _b->data.size() - _b->at, _b->step, _b->failed ? size_t(-1) : _b->fail_at - _b->at});
            std::copy_n(_b->data.data() + _b->at, k, reinterpret_cast<char*>(out.data()));
            _b->at += k;
            return k;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            return _co_read(_b, out);
        }

    private:
        static async::task<expected<size_t, io::error>> _co_read(tracked_ptr<Bytes> b, slice<byte> out) noexcept {
            co_return BytesReader(b).read(out);
        }

        tracked_ptr<Bytes> _b;
    };

    io::reader bytes_reader(const std::string& data, size_t step = size_t(-1), size_t fail_at = size_t(-1)) {
        tracked_ptr b = make_tracked<Bytes>();
        b->data = data;
        b->step = step;
        b->fail_at = fail_at;
        return io::reader(BytesReader(b));
    }

    // The reader's state as chunked_reader makes it for the signed-chunks
    // encoding under the example's credentials at 2013-05-24 (the seed of
    // AwsChunkedUpload)
    tracked_ptr<sigv4::detail::ChunkedReaderState> reader_state(const std::string& wire, const char* seed) {
        tracked_ptr s = make_tracked<sigv4::detail::ChunkedReaderState>();
        s->in = bytes_reader(wire);
        s->mode = sigv4::detail::ChunkMode::signed_chunks;
        s->key = sigv4::detail::signing_key("wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY", "20130524", "us-east-1", "s3");
        s->amz = "20130524T000000Z";
        s->scope = "20130524/us-east-1/s3/aws4_request";
        s->previous = seed;
        return s;
    }

    tracked_ptr<sigv4::detail::ChunkedWriterState> writer_state(const io::reader& body, const char* seed, size_t chunk) {
        tracked_ptr s = make_tracked<sigv4::detail::ChunkedWriterState>();
        s->in = body;
        s->mode = sigv4::detail::ChunkMode::signed_chunks;
        s->key = sigv4::detail::signing_key("wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY", "20130524", "us-east-1", "s3");
        s->amz = "20130524T000000Z";
        s->scope = "20130524/us-east-1/s3/aws4_request";
        s->previous = seed;
        s->chunk = chunk;
        return s;
    }

    std::string all_zero_hex() {
        return std::string(64, '0');
    }
}

TEST(SigV4Secret, TheSigningKeyIsASecretThatZeroesItself) {
    // the IAM example of the AWS documentation (Signature Version 4 signing
    // process, "Derive the signing key"), as IamSigningKeyAndAnotherService
    crypto::secret<32> k = sigv4::signing_key("wJalrXUtnFEMI/K7MDENG+bPxRfiCYEXAMPLEKEY", time::datetime::from_unix(1440938160, time::zone::utc()), "us-east-1", "iam");
    EXPECT_EQ(str(encoding::hex::encode(k.bytes())), "c4afb1cc5771d871763a393e44b703571b55cc28424d1a5e86da6ed3c154a4b9");
    // the same key through the detail form the states use
    auto d = sigv4::detail::signing_key("wJalrXUtnFEMI/K7MDENG+bPxRfiCYEXAMPLEKEY", "20150830", "us-east-1", "iam");
    EXPECT_TRUE(d == k);
    // a move leaves the source zeroed, as secret<N> promises
    crypto::secret<32> moved = std::move(k);
    EXPECT_EQ(str(encoding::hex::encode(k.bytes())), all_zero_hex());
    EXPECT_EQ(str(encoding::hex::encode(moved.bytes())), "c4afb1cc5771d871763a393e44b703571b55cc28424d1a5e86da6ed3c154a4b9");
    // sign_string reads the secret's bytes: the string to sign of the same
    // example gives the documented signature
    std::string sts = "AWS4-HMAC-SHA256\n20150830T123600Z\n20150830/us-east-1/iam/aws4_request\nf536975d06c0309214f805bb90ccff089219ecd68b2577efef23edd43b7e1a59";
    EXPECT_EQ(sigv4::detail::sign_string(moved, sts), "5d672d79c15b13162d9279b0855cfba6789a8edb4c82c400e06b5924a6f2b5d7");
}

TEST(SigV4Secret, TheChunkedReaderDropsItsKeyWhenTheBodyEnds) {
    const char* seed = "4f232c4386841ef735655705268965c44a0e4690baa4adea153f7db9fa80a0a9";
    std::string body(66560, 'a');
    auto encoded = sigv4::chunked_writer(bytes_reader(body), seed, example(), at_2013()).read_all();
    ASSERT_TRUE(encoded);
    std::string wire(reinterpret_cast<const char*>(encoded->data()), encoded->size());
    // the whole body read: the key goes with the final chunk's check
    {
        auto s = reader_state(wire, seed);
        ASSERT_TRUE(s->key);
        sgcl::vector<byte> out(8192);   // an asynchronous read keeps its buffer: owned (DESIGN 682)
        size_t total = 0;
        for (;;) {
            auto n = sigv4::detail::chunked_read(s, out.as_slice()).wait();
            ASSERT_TRUE(n) << str(n.error().message());
            if (*n == 0) {
                break;
            }
            EXPECT_TRUE(s->key) << "the key is needed until the last chunk is checked";
            total += *n;
        }
        EXPECT_EQ(total, body.size());
        EXPECT_TRUE(s->done);
        EXPECT_FALSE(s->key);
        // a read after the end gives 0 and needs no key
        auto again = sigv4::detail::chunked_read(s, out.as_slice()).wait();
        ASSERT_TRUE(again);
        EXPECT_EQ(*again, 0u);
    }
    // a chunk's signature that does not match: the body fails, the key goes
    {
        std::string bad = wire;
        bad[wire.find("0055627c") + 3] = 'f';
        auto s = reader_state(bad, seed);
        sgcl::vector<byte> out(8192);   // an asynchronous read keeps its buffer: owned (DESIGN 682)
        expected<size_t, io::error> last = size_t(1);
        while (last && *last > 0) {
            last = sigv4::detail::chunked_read(s, out.as_slice()).wait();
        }
        ASSERT_FALSE(last);
        EXPECT_TRUE(s->failed);
        EXPECT_FALSE(s->key);
        auto again = sigv4::detail::chunked_read(s, out.as_slice()).wait();
        EXPECT_FALSE(again);
    }
    // a body cut inside a chunk: a malformed body fails the same way
    {
        auto s = reader_state(wire.substr(0, 1000), seed);
        sgcl::vector<byte> out(8192);   // an asynchronous read keeps its buffer: owned (DESIGN 682)
        expected<size_t, io::error> last = size_t(1);
        while (last && *last > 0) {
            last = sigv4::detail::chunked_read(s, out.as_slice()).wait();
        }
        ASSERT_FALSE(last);
        EXPECT_EQ(last.error().code().value(), EBADMSG);
        EXPECT_FALSE(s->key);
    }
}

TEST(SigV4Secret, TheChunkedWriterDropsItsKeyWhenTheBodyEndsOrFails) {
    const char* seed = "4f232c4386841ef735655705268965c44a0e4690baa4adea153f7db9fa80a0a9";
    std::string body(66560, 'a');
    // the body ended: the key goes with the final chunk
    {
        auto s = writer_state(bytes_reader(body), seed, 65536);
        std::string out;
        sgcl::vector<byte> piece(4096);   // owned, as above
        for (;;) {
            auto n = sigv4::detail::chunked_write_read(s, piece.as_slice()).wait();
            ASSERT_TRUE(n) << str(n.error().message());
            if (*n == 0) {
                break;
            }
            out.append(reinterpret_cast<const char*>(piece.data()), *n);
        }
        EXPECT_EQ(out.size(), 66824u);
        EXPECT_EQ(out.substr(out.size() - 86), "0;chunk-signature=b6c6ea8a5354eaf15b3cb7646744f4275b71ea724fed81ceb9323e279d449df9\r\n\r\n");
        EXPECT_TRUE(s->ended);
        EXPECT_FALSE(s->key);
    }
    // the source fails once after the first chunk, 100 bytes into the
    // second, and would give the rest at the reads after it: the error is
    // returned, the key goes, and every later read gives the same error
    // without reading the source again — the reads counted — and never
    // more bytes (the writer keeps its first error; the review of DESIGN
    // 760, T1: before DESIGN 760 the writer read the source again and gave
    // the bytes from 65636 on as a chunk, the 100 before them lost)
    {
        tracked_ptr b = make_tracked<Bytes>();
        b->data = body;
        b->fail_at = 65536 + 100;
        b->fail_once = true;
        auto s = writer_state(io::reader(BytesReader(b)), seed, 65536);
        sgcl::vector<byte> piece(70000);   // an asynchronous read keeps its buffer: owned (DESIGN 682)
        auto first = sigv4::detail::chunked_write_read(s, piece.as_slice()).wait();
        ASSERT_TRUE(first);
        EXPECT_GT(*first, 0u);
        size_t total = *first;
        expected<size_t, io::error> r = size_t(1);
        while (r && *r > 0) {
            r = sigv4::detail::chunked_write_read(s, piece.as_slice()).wait();
            if (r) {
                total += *r;
            }
        }
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code().value(), EIO);
        EXPECT_FALSE(s->key);
        EXPECT_TRUE(b->failed);
        const size_t reads_at_failure = b->reads;
        for (int i = 0; i < 3; ++i) {
            auto again = sigv4::detail::chunked_write_read(s, piece.as_slice()).wait();
            ASSERT_FALSE(again);
            EXPECT_EQ(again.error().code().value(), EIO);
        }
        EXPECT_EQ(b->reads, reads_at_failure);   // the source, which has 924 bytes more to give, is not read again
        EXPECT_EQ(b->at, 65536u + 100);
        EXPECT_EQ(total, 65536u + 17 + 64 + 2 + 2 + 5);   // the first chunk alone: "10000;chunk-signature=<64>\r\n<data>\r\n"
    }
}

// The hex the signature is written in (DESIGN 1582): crypto's constant-time
// coder in place of a table the HMAC's nibbles indexed. The old output is the
// oracle: HexDigits[b >> 4], HexDigits[b & 15] of every byte value, alone and
// in runs of every length up to 256 at every offset of the 16-byte step, so
// that the NEON blocks and the padded rest both meet every value
TEST(SigV4, HexIsTheTablesAtEveryByte) {
    auto table = [](const unsigned char* p, size_t n) {
        std::string out;
        for (size_t i = 0; i < n; ++i) {
            out += sigv4::detail::HexDigits[p[i] >> 4];
            out += sigv4::detail::HexDigits[p[i] & 15];
        }
        return out;
    };
    unsigned char all[256 + 16];
    for (size_t i = 0; i < sizeof all; ++i) {
        all[i] = static_cast<unsigned char>(i * 167 + 13);   // 167 is odd: every value once in each 256
    }
    size_t checked = 0;
    for (unsigned v = 0; v < 256; ++v) {
        const unsigned char b = static_cast<unsigned char>(v);
        ASSERT_EQ(sigv4::detail::hex(&b, 1), table(&b, 1)) << v;
        ++checked;
    }
    for (size_t off = 0; off < 16; ++off) {
        for (size_t n = 0; n + off <= sizeof all && n <= 256; ++n) {
            ASSERT_EQ(sigv4::detail::hex(all + off, n), table(all + off, n)) << off << " " << n;
            ++checked;
        }
    }
    EXPECT_EQ(checked, 256u + 16u * 257u);
}
