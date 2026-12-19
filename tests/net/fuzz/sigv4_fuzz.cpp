//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// AWS Signature Version 4 on any bytes; the first byte picks what the rest
// is, the second is a size the mode uses:
//   0  an Authorization field: parsed; one that parses has an access key,
//      a day of 8 characters, signed headers and a signature of 64
//   1  a query: its canonical form is a fixed point (canonical of
//      canonical is the same), and a value encoded then decoded is itself;
//      a path made canonical for S3 and for another service
//   2  an aws-chunked body read by chunked_reader under a fixed seed (the
//      size byte's low bits pick the encoding: signed chunks, signed with
//      a trailer, unsigned with a trailer), in reads of the given size: it
//      ends or fails with sigv4_rejected or EBADMSG, never more bytes than
//      it had, trailers only of a body that ended; read whole in one piece,
//      the same bytes or the same error and the same trailers
//   3  bytes made aws-chunked by chunked_writer (chunks of the given size;
//      signed, signed with a trailer, unsigned with a trailer) and read
//      back by chunked_reader: the same bytes and the same trailer; one
//      byte of the encoding changed: an error or the same bytes, never
//      other bytes (and a signed trailer never another value)
// Everything reads a malloc'd block of exactly the input's bytes (a
// reader of the harness over it): a read past the end is ASan's to see.
// A large input is read, written and drained in at most ~128 pieces,
// chunks and reads: a read of the decoded body costs the reader's frame
// (about 2 KB with ASan), a chunk its signature, and a piece of the source
// may end a read (a read gives what is there), so 128 of each stay under
// the 1 MB the memory mode allows past 64 x the input (at ~512 an input
// of 0.5-8 KB went over: 1.26 MB for 564 bytes); the frames of the
// harness's own source reader are not the library's (sgcl_fuzz::unmetered,
// DESIGN 756).
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/sigv4_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/async.h>
#include <sgcl/net/sigv4.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace sv = sgcl::net::sigv4;
    namespace sd = sgcl::net::sigv4::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // The bytes of a block outside the managed heap, read in steps of at
    // most `step` (the harness's frame owns the block)
    struct Source {
        const char* p;
        size_t n;
        size_t at = 0;
        size_t step;
    };

    class SourceReader : public io::mixin::reader<SourceReader> {
    public:
        using families = sgcl::families<io::family::reader>;

    public:
        explicit SourceReader(Source* s) noexcept
        : _s(s) {
        }

        expected<size_t, io::error> read(span<byte> out) noexcept {
            size_t k = std::min({out.size(), _s->n - _s->at, _s->step});
            std::copy_n(_s->p + _s->at, k, reinterpret_cast<char*>(out.data()));
            _s->at += k;
            return k;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            sgcl_fuzz::unmetered own;   // the frame of the harness's reader, not the library's
            return _co_read(_s, out);
        }

    private:
        static async::task<expected<size_t, io::error>> _co_read(Source* s, slice<byte> out) noexcept {
            co_return SourceReader(s).read(out);
        }

        Source* _s;
    };

    const char Secret[] = "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY";   // an array: a crypto::secret_text takes it

    sv::verified seed(int mode = 0) {
        sv::verified v;
        v.region = "us-east-1";
        v.service = "s3";
        v.amz_date = "20130524T000000Z";
        v.scope = "20130524/us-east-1/s3/aws4_request";
        v.signature = "4f232c4386841ef735655705268965c44a0e4690baa4adea153f7db9fa80a0a9";
        v.payload_hash = sgcl::string(mode == 0 ? sv::streaming_payload_hash : mode == 1 ? sv::streaming_trailer_payload_hash : sv::streaming_unsigned_trailer_payload_hash);
        return v;
    }

    // The trailer fields a reader handed over
    struct Seen {
        std::string fields;
    };

    function<void(const string&, const string&)> into(tracked_ptr<Seen> s) {
        return [s](const string& n, const string& v) {
            s->fields += std::string(n.as_string_view()) + ":" + std::string(v.as_string_view()) + "\n";
        };
    }

    // What a reader gave: every byte, or the error's text
    struct Answer {
        bool ok = false;
        std::string text;

        bool operator==(const Answer&) const = default;
    };

    // Everything a reader gives, in reads of `step`, or its error, which
    // must be sigv4_rejected or EBADMSG. In one task: a wait per read from
    // this thread would cost a handoff each
    async::task<Answer> co_drain(io::reader r, size_t step) {
        std::string out;
        vector<byte> buf(step);   // managed: an async read keeps its buffer (DESIGN 825)
        for (;;) {
            auto n = co_await r.async_read(buf.as_slice());
            if (!n) {
                check(n.error().code() == net::errc::sigv4_rejected || n.error().code() == std::error_code(EBADMSG, std::system_category()));
                co_return Answer{false, std::string(n.error().message().as_string_view())};
            }
            if (*n == 0) {
                co_return Answer{true, std::move(out)};
            }
            out.append(reinterpret_cast<const char*>(buf.data()), *n);
        }
    }

    Answer answer(io::reader r, size_t step) {
        return async::spawn(co_drain(std::move(r), step)).wait();
    }

    // The bytes, nullopt for an error
    optional<std::string> drain(io::reader r, size_t step) {
        Answer a = answer(std::move(r), step);
        if (!a.ok) {
            return nullopt;
        }
        return std::move(a.text);
    }

    void authorization(std::string_view text) {
        sgcl_fuzz::exact in(text);
        sd::AuthParts a;
        if (sd::authorization_parts(in.view(), a)) {
            check(!a.access_key.empty() && a.day.size() == 8 && !a.signed_headers.empty() && a.signature.size() == 64);
        }
    }

    void query(std::string_view text) {
        sgcl_fuzz::exact in(text);
        std::string c = sd::canonical_query(in.view());
        check(sd::canonical_query(c) == c);
        check(sd::percent_decoded(sd::uri_encoded(in.view(), false)) == text);
        check(sd::percent_decoded(sd::uri_encoded(in.view(), true)) == text);
        std::string p = sd::canonical_uri(in.view(), "s3");
        check(!p.empty());
        (void)sd::canonical_uri(in.view(), "iam");
        (void)sd::header_value(in.view());
        (void)sd::amz_parse(in.view());
    }

    // a large input in at most ~128 reads of the source and of the decoded body, and chunks
    size_t at_least_a_128th(size_t piece, size_t size) {
        return std::max(piece, size / 128);
    }

    // The body in pieces of `step`, then whole in one piece: the same answer
    // (the bytes or the error's text) and the same trailer either way
    void chunked_body(std::string_view text, size_t step) {
        sgcl_fuzz::exact in(text);
        Source src{in.data(), in.size(), 0, at_least_a_128th(std::max<size_t>(step, 1), text.size())};
        tracked_ptr seen = make_tracked<Seen>();
        Answer out = answer(sv::chunked_reader(io::reader(SourceReader(&src)), seed(int(step % 3)), Secret, into(seen)), at_least_a_128th(1 + step % 97, text.size()));
        if (out.ok) {
            check(out.text.size() <= text.size());
        } else {
            check(seen->fields.empty());
        }
        Source one{in.data(), in.size(), 0, std::max<size_t>(in.size(), 1)};
        tracked_ptr seen_one = make_tracked<Seen>();
        Answer whole = answer(sv::chunked_reader(io::reader(SourceReader(&one)), seed(int(step % 3)), Secret, into(seen_one)), 4096);
        check(whole == out);
        check(seen_one->fields == seen->fields);
    }

    void round_trip(std::string_view text, size_t chunk) {
        sgcl_fuzz::exact in(text);
        const int mode = int(chunk % 3);
        sv::credentials c;
        c.access_key = "AKIAIOSFODNN7EXAMPLE";
        c.secret_key = Secret;
        sv::options o;
        o.time = time::datetime::from_unix(1369353600, time::zone::utc());   // 20130524T000000Z
        Source src{in.data(), in.size(), 0, at_least_a_128th(7 + chunk, text.size())};
        size_t chunk_size = at_least_a_128th(8 + chunk * 32, text.size());   // a chunk costs a signature: at most ~128 per input
        std::string value = std::to_string(text.size());
        function<vector<pair<string, string>>()> trailers;
        vector<pair<string, string>> shape;
        if (mode != 0) {
            trailers = [value]() { return vector<pair<string, string>>{{string("x-amz-checksum-test"), string(value)}}; };
            shape.push_back({string("x-amz-checksum-test"), string(value)});
        }
        auto encoded = drain(sv::chunked_writer(io::reader(SourceReader(&src)), mode == 2 ? string() : seed().signature, c, o, chunk_size, trailers), 4096);
        check(encoded.has_value());
        check(encoded->size() == (mode == 0 ? sv::chunked_length(text.size(), chunk_size) : sv::chunked_length(text.size(), chunk_size, shape, mode == 1)));
        sgcl_fuzz::exact wire(*encoded);
        Source back{wire.data(), wire.size(), 0, at_least_a_128th(1 + chunk % 13, wire.size())};
        tracked_ptr seen = make_tracked<Seen>();
        auto decoded = drain(sv::chunked_reader(io::reader(SourceReader(&back)), seed(mode), Secret, into(seen)), at_least_a_128th(1 + chunk % 31 * 16, text.size()));
        check(decoded && *decoded == text);
        check(seen->fields == (mode == 0 ? std::string() : "x-amz-checksum-test:" + value + "\n"));
        // a byte changed: refused, or (a byte the format does not read) the same
        if (!encoded->empty()) {
            std::string bad = *encoded;
            size_t at = (chunk * 7919) % bad.size();
            bad[at] = char(bad[at] ^ 0x20);
            sgcl_fuzz::exact damaged(bad);
            Source d{damaged.data(), damaged.size(), 0, 4096};
            tracked_ptr seen2 = make_tracked<Seen>();
            auto r = drain(sv::chunked_reader(io::reader(SourceReader(&d)), seed(mode), Secret, into(seen2)), 4096);
            check(!r || mode == 2 || *r == text);
            if (r && mode == 1) {
                check(seen2->fields == seen->fields);
            }
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    std::string_view text(reinterpret_cast<const char*>(data + 2), size - 2);
    switch (data[0] % 4) {
        case 0: authorization(text); break;
        case 1: query(text); break;
        case 2: chunked_body(text, data[1]); break;
        case 3: round_trip(text, data[1]); break;
    }
    return 0;
}
