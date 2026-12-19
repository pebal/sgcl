//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/request.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/time/datetime.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

// AWS Signature Version 4: a request signed with a secret key its service
// knows (HMAC-SHA256 over a canonical form of the method, the path, the
// query, the signed fields and the payload's hash, under a key derived for
// the day, the region and the service), as every AWS API and the services
// that speak S3 (MinIO, Cloudflare R2, Backblaze B2, GCS interoperability)
// take it; the presigned URL (the signature in the query); the body signed
// chunk by chunk (aws-chunked). Both sides: sign for a client, verify and
// the chunks' reader for a server
namespace sgcl::inline v1::net::sigv4 {
    // An access key and its secret; the session token of temporary
    // credentials (STS) goes as X-Amz-Security-Token. The secret and the
    // token are crypto::secret_text (RULES 3.17, DESIGN 765): a literal or
    // a designated initializer sets them, a string by name,
    // crypto::secret_text(s); the struct copies them with itself, each
    // copy zeroed when it goes; they are read where the signature is made
    struct credentials {
        string access_key;
        crypto::secret_text secret_key;
        crypto::secret_text session_token;

        // AWS_ACCESS_KEY_ID, AWS_SECRET_ACCESS_KEY and AWS_SESSION_TOKEN of
        // the environment; none when the first two are not both set
        SGCL_API static optional<credentials> from_environment();

        friend bool operator==(const credentials&, const credentials&) noexcept = default;
    };

    // What a signature is made for: the region and the service of its
    // scope, the time (none: now), and whether the payload goes unsigned
    // (UNSIGNED-PAYLOAD: S3 over HTTPS, a body of a stream). verify's
    // payload_hash: the SHA-256 of the body the program read, in hex of
    // either case, for a request signed without X-Amz-Content-Sha256 (a
    // service other than S3 signs its body's hash without sending it),
    // and compared with a hash the request declares (a body other than
    // the one signed refused); empty: the hash of the body the request
    // holds (one made in the program, a received one without a body), and
    // a received request that came with a body is refused
    struct options {
        string region = string("us-east-1");
        string service = string("s3");
        optional<time::datetime> time;
        bool unsigned_payload = false;
        string payload_hash;
    };

    // What a verification establishes of a request: whose key signed it,
    // for which region and service, the payload's hash it declares (a hex
    // SHA-256, UNSIGNED-PAYLOAD or STREAMING-AWS4-HMAC-SHA256-PAYLOAD; the
    // body is checked against it by whoever reads it), when, whether by a
    // presigned URL; the signature and its scope, the seed of aws-chunked
    struct verified {
        string access_key;
        string region;
        string service;
        string payload_hash;
        time::datetime time;
        bool presigned = false;
        string signature;
        string scope;
        string amz_date;
    };

    inline constexpr std::string_view unsigned_payload_hash = "UNSIGNED-PAYLOAD";
    inline constexpr std::string_view streaming_payload_hash = "STREAMING-AWS4-HMAC-SHA256-PAYLOAD";
    inline constexpr std::string_view streaming_trailer_payload_hash = "STREAMING-AWS4-HMAC-SHA256-PAYLOAD-TRAILER";
    inline constexpr std::string_view streaming_unsigned_trailer_payload_hash = "STREAMING-UNSIGNED-PAYLOAD-TRAILER";

    namespace detail {
        using namespace sgcl::net::detail;

        inline constexpr char HexDigits[] = "0123456789abcdef";

        SGCL_API std::string hex(const unsigned char* p, size_t n) noexcept;

        template<size_t N>
        inline std::string hex(const array<byte, N>& a) noexcept {
            return hex(reinterpret_cast<const unsigned char*>(a.data()), N);
        }

        inline std::string sha256_hex(std::string_view s) noexcept {
            return hex(crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size())));
        }

        inline array<byte, 32> hmac(span<const byte> key, std::string_view data) noexcept {
            return crypto::hmac<crypto::sha256>::of(span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()), key);
        }

        // RFC 3986's unreserved characters stay, everything else %XX in upper
        // case; "/" stays in a path
        SGCL_INLINE_HOT constexpr bool unreserved(unsigned char c) noexcept {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~';
        }

        SGCL_API void uri_encode(std::string& out, std::string_view s, bool keep_slash) noexcept;

        SGCL_API std::string uri_encoded(std::string_view s, bool keep_slash) noexcept;

        SGCL_INLINE_HOT int hex_value(char c) noexcept {
            if (c >= '0' && c <= '9') {
                return c - '0';
            }
            c = char(c | 0x20);
            return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        }

        // %XX decoded; a "+" stays a "+" (SigV4 writes a space as %20)
        SGCL_API std::string percent_decoded(std::string_view s) noexcept;

        // The canonical URI: S3's path decoded and encoded once; another
        // service's path as sent encoded again (the AWS rule)
        SGCL_API std::string canonical_uri(std::string_view path, std::string_view service) noexcept;

        // The canonical query: each pair decoded, encoded, sorted by name
        // then value; a name without "=" has an empty value. `skip` is left
        // out (X-Amz-Signature of a presigned URL)
        SGCL_API std::string canonical_query(std::string_view query, std::string_view skip = {}) noexcept;

        // A field's value as canonical headers take it: trimmed, runs of
        // spaces one space
        SGCL_API std::string header_value(std::string_view v) noexcept;

        SGCL_API std::string lowered(std::string_view s) noexcept;

        // "YYYYMMDDTHHMMSSZ" of Unix seconds (the proleptic Gregorian
        // calendar, Howard Hinnant's civil_from_days)
        SGCL_API std::string amz_time(int64_t t) noexcept;

        // Unix seconds of "YYYYMMDDTHHMMSSZ"; none for anything else
        SGCL_API optional<int64_t> amz_parse(std::string_view s) noexcept;

        // The derived key is a secret (RULES 3.17): a crypto::secret<32>, moved
        // never copied, its bytes zeroed when it goes. The secret is read
        // where the chain starts, through as_string_view(); "AWS4" + secret
        // lies in a secret_bytes zeroed as soon as the first step has read it
        SGCL_API crypto::secret<32> signing_key(const crypto::secret_text& secret, std::string_view day, std::string_view region, std::string_view service) noexcept;

        inline std::string sign_string(const crypto::secret<32>& key, std::string_view text) noexcept {
            return hex(hmac(key.bytes(), text));
        }

        // A canonical request and its signed headers' list
        struct Canonical {
            std::string request;
            std::string signed_headers;
        };

        // names: the lower-case names signed, sorted; value(name): its
        // canonical value
        template<class Value>
        inline Canonical canonical_request(std::string_view method, std::string_view uri, std::string_view query, const vector<std::string>& names, Value value, std::string_view payload) noexcept {
            Canonical c;
            c.request.reserve(256);
            c.request += method;
            c.request += '\n';
            c.request += uri;
            c.request += '\n';
            c.request += query;
            c.request += '\n';
            for (auto& n : names) {
                c.request += n;
                c.request += ':';
                c.request += value(n);
                c.request += '\n';
                if (!c.signed_headers.empty()) {
                    c.signed_headers += ';';
                }
                c.signed_headers += n;
            }
            c.request += '\n';
            c.request += c.signed_headers;
            c.request += '\n';
            c.request += payload;
            return c;
        }

        SGCL_API std::string string_to_sign(std::string_view amz_date, std::string_view scope, std::string_view canonical) noexcept;

        // Fields never signed: they change on the way (hop by hop) or are
        // the client's own (User-Agent, as the SDKs leave it out)
        SGCL_API bool unsignable(std::string_view lower) noexcept;

        inline int64_t now_of(const optional<time::datetime>& t) noexcept {
            return t ? t->unix_seconds() : time::now().unix_seconds();
        }

        // The body's SHA-256 a request carries in memory; none for a stream
        SGCL_API optional<std::string> body_hash(const http::detail::RequestImpl& r) noexcept;

        inline io::error rejected(const char* why) noexcept {
            return net_error(net::errc::sigv4_rejected, "sigv4", string(why));
        }
    }

    // The key derived for a day ("20260901"), a region and a service:
    // HMAC-SHA256 of "aws4_request" under the chain from "AWS4" + secret;
    // what signs the strings of a scope (POST policies, event streams). A
    // crypto::secret<32>: read through bytes(), moved not copied (clone() by
    // name), its bytes zeroed when it goes (RULES 3.17). The secret, a
    // crypto::secret_text (a literal converts), is read here and kept nowhere
    SGCL_API crypto::secret<32> signing_key(const crypto::secret_text& secret_key, const time::datetime& day, string_view region, string_view service) noexcept;

    // The request signed in place: X-Amz-Date, X-Amz-Content-Sha256 (S3:
    // the body's hash — a stream's is UNSIGNED-PAYLOAD unless the request
    // carries the field already —, UNSIGNED-PAYLOAD when o asks),
    // X-Amz-Security-Token for a session token, and Authorization:
    // AWS4-HMAC-SHA256 with every field the request has but the hop-by-hop
    // ones and User-Agent, and Host (the URL's) signed. A request whose URL
    // did not parse is left as it is (its send reports invalid_url)
    SGCL_API void sign(net::http::request& r, const credentials& c, const options& o = {}) noexcept;

    // A presigned URL (query-string authentication): the URL with
    // X-Amz-Algorithm, X-Amz-Credential, X-Amz-Date, X-Amz-Expires (whole
    // seconds of expires, 1 s to 7 days; outside them std::invalid_argument,
    // before anything is made), X-Amz-SignedHeaders=host,
    // X-Amz-Security-Token for a session token, and X-Amz-Signature; the
    // payload UNSIGNED-PAYLOAD. An URL that does not parse is given back as
    // it is, the same string (so the URL stays a const string&)
    SGCL_API string presign(string_view method, const string& url, const credentials& c, duration expires, const options& o = {});

    namespace detail {
        // The parts of "AWS4-HMAC-SHA256 Credential=AK/day/region/service/aws4_request,
        // SignedHeaders=a;b, Signature=hex"
        struct AuthParts {
            std::string access_key;
            std::string day;
            std::string region;
            std::string service;
            std::string signed_headers;
            std::string signature;
        };

        SGCL_API bool credential_parts(std::string_view cred, AuthParts& a) noexcept;

        SGCL_API bool authorization_parts(std::string_view h, AuthParts& a) noexcept;

        SGCL_API vector<std::string> split_names(std::string_view s) noexcept;

        SGCL_API bool equal_hex(std::string_view a, std::string_view b) noexcept;

        SGCL_API expected<verified, io::error> verify(const net::http::request& r, const function<optional<crypto::secret_text>(const string&)>& lookup, const options& o, duration max_skew);
    }

    // A request's signature checked, from its Authorization field or its
    // presigned query: the credential's scope (its region and service
    // those of o, when o names them), X-Amz-Date within max_skew of now (a
    // presigned URL: not expired), the access key known to lookup (which
    // gives its secret as a crypto::secret_text, read for the day's key
    // and zeroed as the call ends; nullopt or an empty secret: an unknown
    // access key), the signature over the request as it came, every
    // x-amz-* field of it among the signed ones (CloudFront's X-Amz-Cf-Id,
    // and a presigned request's X-Amz-Content-Sha256, excepted). The
    // payload is the request's declared hash; its body is checked against
    // it by whoever reads it (s3::server streams it, chunked_reader checks
    // aws-chunked). A service other than S3 may leave the field out: then
    // the payload is o.payload_hash, the body's hash the program computed,
    // else the hash of the body the request holds (a request made in the
    // program; a server's request without a body: the empty body's; one
    // with a body is refused without o.payload_hash).
    // net::errc::sigv4_rejected with the reason
    [[nodiscard]] SGCL_API expected<verified, io::error> verify(const net::http::request& r, const function<optional<crypto::secret_text>(const string& access_key)>& lookup, const options& o = {}, duration max_skew = 15 * minute);

    namespace detail {
        // The three encodings of aws-chunked: chunks signed in a chain (the
        // last an empty one, then an empty line), the same with trailer
        // fields after the last chunk and their own signature, and chunks
        // without signatures with trailers (HTTP/1.1's chunked coding)
        enum class ChunkMode : uint8_t { signed_chunks, signed_trailer, unsigned_trailer };

        // The string a chunk's signature signs
        SGCL_API std::string chunk_string(std::string_view amz, std::string_view scope, std::string_view previous, std::string_view chunk_hash) noexcept;

        // The string the trailer's signature signs: its fields as
        // "name:value\n" each, hashed, chained to the last chunk's signature
        SGCL_API std::string trailer_string(std::string_view amz, std::string_view scope, std::string_view previous, std::string_view fields) noexcept;

        // A reader of an aws-chunked body: each chunk's header read, its
        // data passed through (and hashed, when signed), its signature
        // checked against the chain at the chunk's end; the last chunk's
        // too, then the trailer fields, their signature checked, each
        // handed to on_trailer before the end is reported. A chunk that
        // breaks the format is an io::error of EBADMSG; a signature that
        // does not match, net::errc::sigv4_rejected. The bytes are read into
        // one buffer of the state, kept between reads
        struct ChunkedReaderState;   // src/net/sigv4_state.h (the library's alone)

        inline io::error chunk_error(const char* why) noexcept {
            return net_error(net::errc::sigv4_rejected, "aws-chunked", string(why));
        }

        inline io::error chunk_malformed(const char* why) noexcept {
            return io::error(error_code(EBADMSG, std::system_category()), "aws-chunked", string(why));
        }

        // A chunk's header: "<hex size>;chunk-signature=<64 hex>" signed,
        // "<hex size>[;extensions]" unsigned
        SGCL_API expected<void, io::error> chunked_header(ChunkedReaderState& s, std::string_view line) noexcept;

        SGCL_API expected<void, io::error> chunked_check(ChunkedReaderState& s) noexcept;

        // After the last chunk: the empty line, or the trailer fields (and
        // their signature) and the empty line
        SGCL_API async::task<expected<void, io::error>> chunked_trailers(tracked_ptr<ChunkedReaderState> s) noexcept;

        // One read of the decoded body: the data of every chunk in the
        // buffer, across their boundaries, up to the read's size, the
        // source read only while nothing is given (a chunk's last bytes
        // only after its CRLF and signature; an error met after bytes were
        // given is the next read's). The frame of this coroutine is the
        // reader's only one, however many chunks the read covers (the
        // trailers' once, at the body's end): the work between two reads
        // of the source is plain functions, the source awaited from here,
        // so a body that comes in small pieces costs nothing of the
        // reader's a piece (the source's own read is the source's), and a
        // body of small chunks given whole a frame a read, not a chunk.
        // Before, a coroutine a line (768 B) and one a read of the source
        // (512 B): 2.6 MB for a body of 200 bytes read a byte at a time;
        // then a read a chunk, 2 KB a chunk of one byte (DESIGN 756)
        SGCL_API async::task<expected<size_t, io::error>> chunked_read(tracked_ptr<ChunkedReaderState> s, slice<byte> out) noexcept;

        // The same into memory the caller lends and keeps to the read's end:
        // the synchronous read's, which waits for it (DESIGN 825 point 2)
        SGCL_API async::task<expected<size_t, io::error>> chunked_read_lent(tracked_ptr<ChunkedReaderState> s, span<byte> out) noexcept;

        class ChunkedReader : public io::mixin::reader<ChunkedReader> {
        public:
            using families = sgcl::families<io::family::reader>;

            explicit ChunkedReader(tracked_ptr<ChunkedReaderState> s) noexcept
            : _s(std::move(s)) {
            }

            expected<size_t, io::error> read(span<byte> out) {
                return chunked_read_lent(_s, out).wait();
            }

            async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
                return chunked_read(_s, out);
            }

        private:
            tracked_ptr<ChunkedReaderState> _s;
        };

        // The writer's side: the body read in chunks of `chunk` bytes, each
        // put out with its header (and its signature), then the last one
        // and the trailer fields asked for at the end
        struct ChunkedWriterState;   // src/net/sigv4_state.h (the library's alone)

        SGCL_API void chunk_put(ChunkedWriterState& s, std::string_view d) noexcept;

        SGCL_API void chunk_end(ChunkedWriterState& s);   // calls the program's trailers()

        SGCL_API async::task<expected<size_t, io::error>> chunked_write_read(tracked_ptr<ChunkedWriterState> s, slice<byte> dst) noexcept;

        SGCL_API async::task<expected<size_t, io::error>> chunked_write_read_lent(tracked_ptr<ChunkedWriterState> s, span<byte> dst) noexcept;

        class ChunkedWriter : public io::mixin::reader<ChunkedWriter> {
        public:
            using families = sgcl::families<io::family::reader>;

            explicit ChunkedWriter(tracked_ptr<ChunkedWriterState> s) noexcept
            : _s(std::move(s)) {
            }

            expected<size_t, io::error> read(span<byte> out) {
                return chunked_write_read_lent(_s, out).wait();
            }

            async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
                return chunked_write_read(_s, out);
            }

        private:
            tracked_ptr<ChunkedWriterState> _s;
        };
    }

    // An aws-chunked body read back (a server's side), its encoding the
    // seed's payload (from verify): STREAMING-AWS4-HMAC-SHA256-PAYLOAD, its
    // chunks signed in the chain that starts at the request's signature
    // under the secret of its key; ...-PAYLOAD-TRAILER, the same and the
    // trailer fields after the last chunk, their x-amz-trailer-signature
    // checked; STREAMING-UNSIGNED-PAYLOAD-TRAILER, chunks without
    // signatures and the trailer (the secret not used). The secret, a
    // crypto::secret_text, is read once, for the day's key, and kept
    // nowhere. Each chunk's
    // signature is checked at its end; the trailer's fields, signed when
    // they are, go to on_trailer (name lower case, value trimmed) before
    // the end of the body is reported. A signature that does not match is
    // the read's error, net::errc::sigv4_rejected; a body that breaks the
    // format, an io::error of EBADMSG
    SGCL_API io::reader chunked_reader(const io::reader& body, const verified& seed, const crypto::secret_text& secret_key, const function<void(const string&, const string&)>& on_trailer = {});

    // A body made aws-chunked (a client's side): the chunks of `chunk`
    // bytes of body, each signed in the chain from seed_signature (the
    // request's Authorization signature, made with X-Amz-Content-Sha256 of
    // STREAMING-AWS4-HMAC-SHA256-PAYLOAD, or ...-PAYLOAD-TRAILER when there
    // are trailers; the Content-Encoding aws-chunked and
    // X-Amz-Decoded-Content-Length), the time and scope of o. With
    // trailers, the fields it gives at the body's end follow the last
    // chunk (a checksum the program computed as the body was read), signed
    // too. An empty seed_signature writes the chunks unsigned
    // (STREAMING-UNSIGNED-PAYLOAD-TRAILER: for HTTPS, the credentials not
    // used)
    SGCL_API io::reader chunked_writer(const io::reader& body, string_view seed_signature, const credentials& c, const options& o, size_t chunk = 64 * 1024,
                                     const function<vector<pair<string, string>>()>& trailers = {});

    // The Content-Length of aws-chunked's encoding of a body of this many
    // bytes in chunks of `chunk` bytes: signed, without trailers (1); with
    // the trailer fields given — their values of their final length, as a
    // checksum's base64 is — signed or not (2)
    SGCL_API uint64_t chunked_length(uint64_t decoded_length, size_t chunk = 64 * 1024) noexcept;

    SGCL_API uint64_t chunked_length(uint64_t decoded_length, size_t chunk, const vector<pair<string, string>>& trailers, bool signed_chunks = true) noexcept;

    // The signature of a request signed for aws-chunked: sign() of a
    // request with X-Amz-Content-Sha256 STREAMING-AWS4-HMAC-SHA256-PAYLOAD
    // set, read from its Authorization; "" when it has none
    SGCL_API string signature_of(const net::http::request& r) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::sigv4::credentials) == 184);
    static_assert(alignof(sgcl::net::sigv4::credentials) == 8);
    static_assert(sizeof(sgcl::net::sigv4::options) == 56);
    static_assert(alignof(sgcl::net::sigv4::options) == 8);
    static_assert(sizeof(sgcl::net::sigv4::verified) == 80);
    static_assert(alignof(sgcl::net::sigv4::verified) == 8);
}
#endif
// ABI layout end
