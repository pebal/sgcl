//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/s3/server.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/error.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/hash/detail/crc.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/s3/types.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/async/sweep_lock.h>
#include <src/core/detail/counted_memory.h>
#include <src/crypto/detail/key_gate.h>

#include <sgcl/net/s3/server.h>
#include <sgcl/core/detail/thread.h>   // dies_in_sweep
#include <sgcl/async/mutex.h>
#include <sgcl/async/select.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/xml.h>
#include <src/net/s3/detail/store.h>
#include <src/crypto/detail/wiped.h>
#include <src/net/detail/mail_auth.h>
#include <src/net/detail/secret_base64.h>
#include <src/net/s3/types_state.h>
#include <src/net/s3/detail/store_state.h>
#include <src/net/http/request_state.h>
#include <src/net/s3/server_state.h>
#include <src/net/detail/thrown.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string_view>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iterator>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::s3 {
    expected<storage, io::error> storage::directory(string_view root) {
        tracked_ptr s = make_tracked<detail::StoreState>();
        s->memory = false;
        std::string r(root);
        while (r.size() > 1 && r.back() == '/') {
            r.pop_back();
        }
        s->root = r;
        auto l = detail::load_directory(*s);
        if (!l) {
            return unexpected(l.error());
        }
        return storage(std::move(s));
    }

    storage storage::memory() {
        tracked_ptr s = make_tracked<detail::StoreState>();
        s->memory = true;
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(s->salt.data()), s->salt.size()));
        return storage(std::move(s));
    }

    auto storage::buckets() const -> vector<string> {
        std::vector<std::string> names;   // plain, under the lock; the strings made after it (RULES 3.8)
        {
            async::detail::SweepLock g(_s->lock, detail::StoreLockName);
            names.reserve(_s->buckets.size());
            for (auto& [n, b] : _s->buckets) {
                names.push_back(n);
            }
        }
        vector<string> out;
        out.reserve(names.size());
        for (auto& n : names) {
            out.push_back(string(n));
        }
        return out;
    }

    bool storage::is_memory() const noexcept {
        return _s->memory;
    }

    namespace detail {
        void answer_error(net::http::response_writer& w, const Ctx& c, const error& e) {
            string resource = c.key.empty() ? string::concat("/", c.bucket) : string::concat("/", c.bucket, "/", c.key);
            error full(e.code(), e.text(), e.status() ? e.status() : 500, resource, c.request_id);
            w.set_status(full.status());
            if (!c.head) {
                w.set_header("Content-Type", "application/xml");
                w.write(string(error_xml(full)));
            }
        }

        async::task<> emit(tracked_ptr<ServerState> s, event e) noexcept {
            if (!s->on_event && !s->events_wanted.load(std::memory_order_relaxed)) {
                co_return;
            }
            if (s->block_when_full) {
                (void)co_await s->events.send(std::move(e));
            } else if (!s->events.try_send(std::move(e))) {
                s->dropped.fetch_add(1, std::memory_order_relaxed);
            }
        }

        event event_of(EventKind k, std::string_view bucket, const Version& v, std::string_view access_key) {
            event e;
            e.kind = k;
            e.bucket = string(bucket);
            e.key = string(v.key);
            e.version_id = v.id == "null" ? string() : string(v.id);
            e.etag = string(v.etag);
            e.size = v.size;
            e.time = time::datetime::from_unix_milli(v.mtime_ms, time::zone::utc());
            e.access_key = string(access_key);
            return e;
        }

        async::mutex& key_lock(ServerState& s, std::string_view bucket, std::string_view key) {
            uint64_t h = 1469598103934665603ull;
            for (char c : bucket) {
                h = (h ^ uint8_t(c)) * 1099511628211ull;
            }
            h = (h ^ '/') * 1099511628211ull;
            for (char c : key) {
                h = (h ^ uint8_t(c)) * 1099511628211ull;
            }
            return s.key_locks[size_t(h % s.key_locks.size())];
        }

        const s3::key* key_of(const ServerState& s, std::string_view ak) {
            for (auto& k : s.keys) {
                if (k.access_key.as_string_view() == ak) {
                    return &k;
                }
            }
            return nullptr;
        }

        access access_to(const s3::key& k, std::string_view bucket) {
            if (k.buckets.empty()) {
                return access::read_write;
            }
            access best = access::none;
            for (auto& [b, a] : k.buckets) {
                if (b.as_string_view() == "*" || b.as_string_view() == bucket) {
                    best = std::max(best, a);
                }
            }
            return best;
        }

        bool allowed(const ServerState& s, const Ctx& c, operation op, std::string_view bucket, std::string_view key, std::string_view version, const net::http::request& r) {
            if (!c.access_key.empty()) {
                const s3::key* k = key_of(s, c.access_key.as_string_view());
                if (!k) {
                    return false;
                }
                if (admin_only(op) && !k->admin) {
                    return false;
                }
                if (op != operation::list_buckets && !admin_only(op)) {
                    access a = access_to(*k, bucket);
                    if (a == access::none || (writes(op) && a != access::read_write)) {
                        return false;
                    }
                }
            } else if (!s.allow_anonymous || !s.authorize) {
                return false;
            }
            if (s.authorize) {
                request_info i;
                i.access_key = c.access_key;
                i.operation = op;
                i.bucket = string(bucket);
                i.key = string(key);
                i.version_id = string(version);
                i.client = r.remote_endpoint();
                return s.authorize(i);
            }
            return true;
        }

        error auth_error(const io::error& e) {
            std::string_view m = e.path().as_string_view();
            if (m.find("unknown access key") != std::string_view::npos) {
                return s3_error("InvalidAccessKeyId", "The AWS Access Key Id you provided does not exist in our records.", 403);
            }
            if (m.find("too skewed") != std::string_view::npos) {
                return s3_error("RequestTimeTooSkewed", "The difference between the request time and the server's time is too large.", 403);
            }
            if (m.find("expired") != std::string_view::npos) {
                return s3_error("AccessDenied", "Request has expired", 403);
            }
            if (m.find("HeadersNotSigned") != std::string_view::npos) {
                return s3_error("AccessDenied", "There were headers present in the request which were not signed", 403);
            }
            if (m.find("does not match") != std::string_view::npos) {
                return s3_error("SignatureDoesNotMatch", "The request signature we calculated does not match the signature you provided.", 403);
            }
            if (m.find("region") != std::string_view::npos) {
                return s3_error("AuthorizationHeaderMalformed", "The authorization header is malformed; the region is wrong.", 400);
            }
            return error(string("AuthorizationHeaderMalformed"), e.path(), 400);
        }

        expected<WantChecksum, error> wanted_checksum(const net::http::request& r, checksum fallback) {
            WantChecksum w;
            int given = 0;
            for (auto f : r.headers()) {   // one pass over the fields, no name made per algorithm
                std::string_view n = f.first.as_string_view();
                if (n.size() > 15 && mail_iequal(n.substr(0, 15), "x-amz-checksum-")) {
                    checksum c = checksum_named(n.substr(15));
                    if (c != checksum::none && !f.second.empty()) {
                        ++given;
                        w.alg = c;
                        w.value = std::string(f.second.as_string_view());
                    }
                }
            }
            if (given > 1) {
                return unexpected(s3_error("InvalidRequest", "Expecting a single x-amz-checksum- header. Multiple checksum Types are not allowed.", 400));
            }
            std::string_view t = r.header("x-amz-trailer").as_string_view();
            if (!t.empty()) {
                std::string name = sigv4::detail::lowered(sigv4::detail::header_value(t));
                checksum c = name.substr(0, 15) == "x-amz-checksum-" ? checksum_named(std::string_view(name).substr(15)) : checksum::none;
                if (c == checksum::none || given) {
                    return unexpected(s3_error("InvalidRequest", "The value specified in the x-amz-trailer header is not supported", 400));
                }
                w.alg = c;
                w.trailer = name;
            }
            if (w.alg == checksum::none) {
                std::string_view sdk = r.header("x-amz-sdk-checksum-algorithm").as_string_view();
                if (!sdk.empty()) {
                    w.alg = checksum_named(sigv4::detail::header_value(sdk));
                    if (w.alg == checksum::none) {
                        return unexpected(s3_error("InvalidRequest", "Value for x-amz-sdk-checksum-algorithm header is invalid.", 400));
                    }
                } else {
                    w.alg = fallback;
                }
            }
            if (!w.value.empty() && checksum_raw(w.alg, w.value).empty()) {
                return unexpected(s3_error("InvalidRequest", "Value for " + checksum_field(w.alg) + " header is invalid.", 400));
            }
            return w;
        }

        // rules-lint: ok dir: the blob's directory, a path the server made of an existing bucket and a valid key (at most 1024 bytes) or of
        // an upload's id, moved into blob_begin at the first suspension: empty from then on, across the body's reads
        async::task<expected<Received, error>> receive(tracked_ptr<ServerState> s, Ctx c, net::http::request r, std::string dir, optional<crypto::secret<32>> key, uint64_t limit,
                                                              checksum fallback) noexcept {
            // a write that sends no checksum gets a CRC64NVME of its own, as S3's since 2025
            auto want = wanted_checksum(r, fallback);
            if (!want) {
                co_return unexpected(want.error());
            }
            io::reader body = r.body();
            optional<uint64_t> declared = r.content_length();
            // a view into the signature the request's Ctx (this frame's) keeps
            const std::string_view payload = c.auth ? c.auth->payload_hash.as_string_view() : std::string_view(sigv4::unsigned_payload_hash);
            bool check_sha = payload.size() == 64;
            tracked_ptr trailers = make_tracked<TrailerFields>();
            const bool streaming = payload == sigv4::streaming_payload_hash || payload == sigv4::streaming_trailer_payload_hash || payload == sigv4::streaming_unsigned_trailer_payload_hash;
            if (streaming) {
                body = sigv4::chunked_reader(body, *c.auth, c.secret, [trailers](const string& n, const string& v) {
                    trailers->fields.push_back({n, v});
                });
                std::string_view d = r.header("X-Amz-Decoded-Content-Length").as_string_view();
                if (d.empty() || d.size() > 20 || d.find_first_not_of("0123456789") != std::string_view::npos) {
                    co_return unexpected(s3_error("MissingContentLength", "aws-chunked without x-amz-decoded-content-length", 411));
                }
                declared = std::strtoull(std::string(d).c_str(), nullptr, 10);
                if (!want->trailer.empty() && payload == sigv4::streaming_payload_hash) {
                    co_return unexpected(s3_error("InvalidRequest", "x-amz-trailer needs a payload with a trailer", 400));
                }
            } else if (payload != sigv4::unsigned_payload_hash && !check_sha) {
                co_return unexpected(s3_error("NotImplemented", "this x-amz-content-sha256 is not served", 501));
            } else if (!want->trailer.empty()) {
                co_return unexpected(s3_error("InvalidRequest", "x-amz-trailer needs an aws-chunked payload with a trailer", 400));
            }
            if (declared && *declared > limit) {
                co_return unexpected(s3_error("EntityTooLarge", "Your proposed upload exceeds the maximum allowed object size.", 400));
            }
            auto w = co_await blob_begin(s->store, std::move(dir), std::move(key));   // the directory moved into the call at its await (DESIGN 1429)
            if (!w) {
                co_return unexpected(s3_error("InternalError", "the storage refused the write", 500));
            }
            crypto::md5 md5;
            crypto::sha256 sha;
            Checksummer sum(want->alg);
            // rules-lint: ok short: a segment's path and a checksum
            Received out;
            // a buffer of the body's size up to 256 KB: a small object's is not 256 KB zeroed
            vector<byte> buf;   // managed: the reads are given a slice with its owner, which the write keeps (DESIGN 825)
            sgcl::detail::VectorOverwrite::resize(buf, size_t(declared ? std::clamp<uint64_t>(*declared, 1, 256 * 1024) : 256 * 1024));   // only the bytes a read wrote are used
            uint64_t total = 0;
            for (;;) {
                auto n = co_await body.async_read(buf.as_slice());
                if (!n) {
                    blob_abandon(**w);
                    if (n.error().code().category() == net::category() && n.error().code() == net::errc::sigv4_rejected) {
                        co_return unexpected(s3_error("SignatureDoesNotMatch", std::string(n.error().message().as_string_view()), 403));
                    }
                    if (n.error().code() == std::error_code(EBADMSG, std::system_category())) {
                        co_return unexpected(s3_error("IncompleteBody", "the aws-chunked body is malformed", 400));
                    }
                    co_return unexpected(s3_error("IncompleteBody", "You did not provide the number of bytes specified by the Content-Length HTTP header.", 400));
                }
                if (*n == 0) {
                    break;
                }
                total += *n;
                if (total > limit || (declared && total > *declared)) {
                    blob_abandon(**w);
                    if (total > limit) {
                        co_return unexpected(s3_error("EntityTooLarge", "Your proposed upload exceeds the maximum allowed object size.", 400));
                    }
                    co_return unexpected(s3_error("IncompleteBody", "the body is longer than x-amz-decoded-content-length", 400));
                }
                const slice<const byte> got = buf.as_slice(0, *n);
                md5.update(got);
                if (check_sha) {
                    sha.update(got);
                }
                sum.update(got);
                auto wr = co_await blob_write(*w, got);
                if (!wr) {
                    blob_abandon(**w);
                    co_return unexpected(s3_error("InternalError", "the storage refused the write", 500));
                }
            }
            if (declared && total != *declared) {
                blob_abandon(**w);
                co_return unexpected(s3_error("IncompleteBody", "You did not provide the number of bytes specified by the Content-Length HTTP header.", 400));
            }
            // rules-lint: ok K6: a payload's hash, compared with its header
            if (check_sha && !sigv4::detail::equal_hex(sigv4::detail::hex(sha.value()), payload)) {
                blob_abandon(**w);
                co_return unexpected(s3_error("XAmzContentSHA256Mismatch", "The provided 'x-amz-content-sha256' header does not match what was computed.", 400));
            }
            auto digest = md5.value();
            std::memcpy(out.md5.data(), digest.data(), 16);
            std::string_view cmd5 = r.header("Content-MD5").as_string_view();
            if (!cmd5.empty()) {
                // rules-lint: ok K6: the Content-MD5 header
                auto want_md5 = encoding::base64::standard.decode(string(cmd5));
                if (!want_md5 || want_md5->size() != 16 || !std::equal(want_md5->begin(), want_md5->end(), reinterpret_cast<const byte*>(digest.data()))) {
                    blob_abandon(**w);
                    co_return unexpected(s3_error("BadDigest", "The Content-MD5 you specified did not match what we received.", 400));
                }
            }
            if (want->alg != checksum::none) {
                std::string given = want->value;
                if (!want->trailer.empty()) {
                    for (auto& f : trailers->fields) {
                        if (f.first.as_string_view() == want->trailer) {
                            given = std::string(f.second.as_string_view());
                        }
                    }
                    if (given.empty() || checksum_raw(want->alg, given).empty()) {
                        blob_abandon(**w);
                        co_return unexpected(s3_error("MalformedTrailerError", "The request contained trailing data that was not well-formed or did not conform to our published schema.", 400));
                    }
                }
                out.alg = want->alg;
                out.checksum_base64 = sum.base64();
                if (!given.empty() && checksum_raw(want->alg, given) != sum.raw()) {
                    blob_abandon(**w);
                    co_return unexpected(bad_checksum(want->alg));
                }
            }
            auto seg = co_await blob_finish(*w);
            if (!seg) {
                co_return unexpected(s3_error("InternalError", "the storage refused the write", 500));
            }
            out.segment = *seg;
            out.size = total;
            co_return out;
        }

        std::array<unsigned char, 16> key_md5(const crypto::secret<32>& key) noexcept {
            std::array<unsigned char, 16> d;
            {
                // finished in place (no value(), which would copy the hasher); the hasher zeroed as it goes
                crypto::detail::Wiped<crypto::md5> h;
                h->update(key.bytes());
                crypto::detail::HashAccess::finish(*h, d.data());
            }
            return d;
        }

        expected<optional<crypto::secret<32>>, error> customer_key(const net::http::request& r, bool copy_source) {
            std::string prefix = copy_source ? "x-amz-copy-source-server-side-encryption-customer-" : "x-amz-server-side-encryption-customer-";
            std::string_view alg = r.header(string(prefix + "algorithm")).as_string_view();
            // the key's base64, as the protocol sends it: the request's own field, read where it lies
            string k = r.header(string(prefix + "key"));
            std::string_view m = r.header(string(prefix + "key-MD5")).as_string_view();
            if (alg.empty() && k.empty() && m.empty()) {
                return optional<crypto::secret<32>>();
            }
            if (alg != "AES256") {
                return unexpected(s3_error("InvalidArgument", "The SSE-C algorithm is AES256.", 400));
            }
            // a strict base64 of 32 bytes is 44 characters: any other length is no key of 256 bits (and is
            // refused before the decoding, whose buffer holds the 33 bytes 44 characters can give)
            // The key's characters index no table: the constant-time coder (DESIGN 1582)
            constexpr size_t KeyText = net::detail::base64_secret_size(32);
            crypto::secret_bytes raw;   // inline, zeroed when it goes
            const bool key_read = k.size() == KeyText && net::detail::decode_base64_secret(k.as_string_view(), raw);
            // rules-lint: ok K6: the key's MD5 header; the key takes the constant-time coder above
            auto md5 = encoding::base64::standard.decode(string(m));
            if (!key_read || raw.size() != 32 || !md5 || md5->size() != 16) {
                return unexpected(s3_error("InvalidArgument", "The SSE-C key must be 256 bits, with its MD5.", 400));
            }
            auto out = crypto::detail::SecretAccess::make<32>();
            std::memcpy(crypto::detail::SecretAccess::data(out), raw.as_span().data(), 32);
            auto d = key_md5(out);
            if (!std::equal(md5->begin(), md5->end(), reinterpret_cast<const byte*>(d.data()))) {
                return unexpected(s3_error("InvalidArgument", "The SSE-C key's MD5 does not match the key.", 400));
            }
            return optional<crypto::secret<32>>(std::move(out));
        }

        // SSE-S3 after server::close(): the master key zeroed, so no data
        // key of it is wrapped or unwrapped (an anonymous request's, the
        // signed ones being refused before); 403, which no client retries
        inline error master_closed() {
            return s3_error("AccessDenied", "The server is closed: its SSE-S3 master key is zeroed.", 403);
        }

        expected<WriteSse, error> write_sse(const ServerState& s, const net::http::request& r, std::string_view bucket, std::string_view key) {
            WriteSse out;
            auto ck = customer_key(r);
            if (!ck) {
                return unexpected(ck.error());
            }
            std::string_view asked = r.header("x-amz-server-side-encryption").as_string_view();
            if (!asked.empty() && asked != "AES256") {
                return unexpected(s3_error("NotImplemented", "Only AES256 (SSE-S3) and SSE-C are served.", 501));
            }
            if (!*ck && asked.empty() && !s.encrypt_all) {
                return out;
            }
            // the object's data key, drawn into the secret itself
            auto dk = crypto::detail::SecretAccess::make<32>();
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(crypto::detail::SecretAccess::data(dk)), 32));
            std::string aad = std::string(bucket) + "/" + std::string(key);
            if (*ck) {
                if (!r.tls()) {
                    return unexpected(s3_error("InvalidRequest", "Requests specifying Server Side Encryption with Customer provided keys must be made over a secure connection.", 400));
                }
                out.info.kind = 2;
                out.info.wrapped = wrap_key((*ck)->bytes(), dk, aad);
                out.info.key_hmac = customer_hmac(*s.store, **ck);
                auto d = key_md5(**ck);
                // rules-lint: ok K6: the key's MD5, a header of the answer
                out.info.key_md5 = std::string(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(d.data()), d.size())).as_string_view());
            } else {
                if (!s.master.given) {
                    return unexpected(s3_error("NotImplemented", "SSE-S3 needs the server's master key.", 501));
                }
                const crypto::detail::KeyUse<const MasterKey> use(s.master);
                if (!use) {
                    return unexpected(master_closed());
                }
                out.info.kind = 1;
                out.info.wrapped = wrap_key(s.master.key->bytes(), dk, aad);
            }
            out.data_key = std::move(dk);   // the move zeroes dk
            return out;
        }

        expected<optional<crypto::secret<32>>, error> read_key(const ServerState& s, const net::http::request& r, std::string_view bucket, const Version& v, bool copy_source) {
            std::string aad = std::string(bucket) + "/" + v.key;
            if (v.sse.kind == 0) {
                return optional<crypto::secret<32>>();
            }
            if (v.sse.kind == 1) {
                if (!s.master.given) {
                    return unexpected(s3_error("InternalError", "the master key of SSE-S3 is not set", 500));
                }
                const crypto::detail::KeyUse<const MasterKey> use(s.master);
                if (!use) {
                    return unexpected(master_closed());
                }
                auto k = unwrap_key(s.master.key->bytes(), v.sse.wrapped, aad);
                if (!k) {
                    return unexpected(s3_error("InternalError", "a data key that does not unwrap", 500));
                }
                return k;
            }
            auto ck = customer_key(r, copy_source);
            if (!ck) {
                return unexpected(ck.error());
            }
            if (!*ck) {
                return unexpected(s3_error("InvalidRequest", "The object was stored using a form of Server Side Encryption. The correct parameters must be provided to retrieve the object.", 400));
            }
            // rules-lint: ok K6: the stored HMAC check of the key, compared
            if (!sigv4::detail::equal_hex(customer_hmac(*s.store, **ck), v.sse.key_hmac)) {
                return unexpected(s3_error("AccessDenied", "The SSE-C key does not match the object's.", 403));
            }
            auto k = unwrap_key((*ck)->bytes(), v.sse.wrapped, aad);
            if (!k) {
                return unexpected(s3_error("AccessDenied", "The SSE-C key does not match the object's.", 403));
            }
            return k;
        }

        std::string etag_of(const std::array<unsigned char, 16>& md5, const WriteSse& sse) {
            if (sse.info.kind == 2 && sse.data_key) {
                auto h = crypto::hmac<crypto::sha256>::of(span<const byte>(reinterpret_cast<const byte*>(md5.data()), 16), sse.data_key->bytes());
                // rules-lint: ok K6: an ETag, public
                return sigv4::detail::hex(reinterpret_cast<const unsigned char*>(h.data()), 16);
            }
            return sigv4::detail::hex(md5.data(), 16);
        }

        BucketPlain* bucket_of(StoreState& s, std::string_view name) {
            auto it = s.buckets.find(std::string(name));
            return it == s.buckets.end() ? nullptr : &it->second;
        }

        // Whether the bucket is there: one look under the store's lock
        bool bucket_exists(StoreState& st, std::string_view name) {
            async::detail::SweepLock g(st.lock, StoreLockName);
            return bucket_of(st, name) != nullptr;
        }

        // A blob let go of: its entry under the store's lock, its file after it
        void drop_blob(StoreState& st, const Segment& seg) {
            Removals later;
            {
                async::detail::SweepLock g(st.lock, StoreLockName);
                blob_remove(st, seg, later);
            }
            later.run();
        }

        const Version* current(const BucketPlain& b, std::string_view key) {
            auto it = b.keys.find(key);
            if (it == b.keys.end() || it->second.empty() || it->second.front().delete_marker) {
                return nullptr;
            }
            return &it->second.front();
        }

        const Version* version_of_id(const BucketPlain& b, std::string_view key, std::string_view id) {
            auto it = b.keys.find(key);
            if (it == b.keys.end()) {
                return nullptr;
            }
            for (auto& v : it->second) {
                if (v.id == id || (id == "null" && v.id == "null")) {
                    return &v;
                }
            }
            return nullptr;
        }

        // rules-lint: ok short: a bucket's name
        async::task<expected<Version, error>> commit(tracked_ptr<ServerState> s, std::string bucket, Version v, std::string if_none_match, std::string if_match, optional<EventKind> as, bool keep_segments) noexcept {
            auto& m = key_lock(*s, bucket, v.key);
            auto guard = co_await m.scoped_lock();
            enum event::kind kind = event::kind::created;
            Refusal no;
            {
                async::detail::SweepLock g(s->store->lock, StoreLockName);
                BucketPlain* b = bucket_of(*s->store, bucket);
                const Version* cur = b ? current(*b, v.key) : nullptr;
                if (!b) {
                    no = no_such_bucket();
                } else if (if_none_match == "*" && cur) {
                    no = Refusal{"PreconditionFailed", "At least one of the pre-conditions you specified did not hold", 412};
                } else if (!if_match.empty() && (!cur || unquoted(if_match) != cur->etag)) {
                    no = cur ? Refusal{"PreconditionFailed", "At least one of the pre-conditions you specified did not hold", 412} : no_such_key();
                } else {
                    v.id = b->versioning == 1 ? new_version_id(*s->store) : std::string("null");
                    if (b->versioning == 1) {
                        kind = v.delete_marker ? event::kind::delete_marker_created : event::kind::version_created;
                    } else if (v.delete_marker) {
                        kind = event::kind::delete_marker_created;
                    }
                }
            }
            if (no) {
                co_return unexpected(no.make());
            }
            auto saved = co_await save_version(s->store, bucket, v);
            if (!saved) {
                // the blobs go with the version, but a multipart upload's
                // parts (keep_segments): the upload keeps them for its retry
                if (!keep_segments) {
                    Removals later;
                    {
                        async::detail::SweepLock lk(s->store->lock, StoreLockName);
                        for (auto& g : v.segments) {
                            blob_remove(*s->store, g, later);
                        }
                    }
                    later.run();
                }
                co_return unexpected(s3_error("InternalError", "the storage refused the write", 500));
            }
            Removals later;
            {
                // plain, filled under the lock and gone with it, before the
                // emit's suspension (DESIGN 1429)
                std::vector<Segment> gone;
                async::detail::SweepLock g(s->store->lock, StoreLockName);
                BucketPlain* b = bucket_of(*s->store, bucket);
                if (b) {
                    auto& vs = b->keys[v.key];
                    for (size_t i = 0; i < vs.size(); ++i) {
                        if (vs[i].id == v.id) {
                            for (auto& seg : vs[i].segments) {
                                gone.push_back(seg);
                            }
                            vs.erase(vs.begin() + std::ptrdiff_t(i));
                            break;
                        }
                    }
                    vs.insert(vs.begin(), v);
                }
                for (auto& seg : gone) {
                    bool used = false;
                    for (auto& seg2 : v.segments) {
                        used |= seg2.blob == seg.blob;
                    }
                    if (!used) {
                        blob_remove(*s->store, seg, later);
                    }
                }
            }
            later.run();
            co_await emit(s, event_of(as ? *as : kind, bucket, v, v.access_key));
            co_return v;
        }

        // rules-lint: ok a bucket that exists, a key of at most 1024 bytes, a version id from the request and an access key the program's lookup took; across the key's lock and
        // the store's file I/O, which no peer holds
        async::task<bool> drop_version(tracked_ptr<ServerState> s, std::string bucket, std::string key, std::string id, EventKind kind, std::string access_key) noexcept {
            auto& m = key_lock(*s, bucket, key);
            auto guard = co_await m.scoped_lock();
            event e;
            {
                // the version dropped, gone with this scope before the emit's
                // suspension: its event carries what is told (DESIGN 1429)
                optional<Version> dropped;
                Removals later;
                {
                    async::detail::SweepLock g(s->store->lock, StoreLockName);
                    BucketPlain* b = bucket_of(*s->store, bucket);
                    if (!b) {
                        co_return false;
                    }
                    auto it = b->keys.find(key);
                    if (it == b->keys.end()) {
                        co_return false;
                    }
                    auto& vs = it->second;
                    for (size_t i = 0; i < vs.size(); ++i) {
                        if (vs[i].id == id) {
                            dropped = vs[i];
                            vs.erase(vs.begin() + std::ptrdiff_t(i));
                            break;
                        }
                    }
                    if (!dropped) {
                        co_return false;
                    }
                    if (vs.empty()) {
                        b->keys.erase(it);
                    }
                    remove_version_file(*s->store, bucket, *dropped, later);
                    for (auto& seg : dropped->segments) {
                        blob_remove(*s->store, seg, later);
                    }
                }
                later.run();
                e = event_of(kind, bucket, *dropped, access_key);
            }
            co_await emit(s, std::move(e));
            co_return true;
        }

        void list_buckets(ServerState& s, const Ctx& c, const net::http::request& r, net::http::response_writer& w) {
            XmlOut x;
            x.open("ListAllMyBucketsResult", true);
            x.s += owner_xml(c);
            x.open("Buckets");
            // the names and times copied under the lock; the keys' and the
            // program's checks after it (the hook may make anything)
            std::vector<pair<std::string, int64_t>> all;
            {
                async::detail::SweepLock g(s.store->lock, StoreLockName);
                all.reserve(s.store->buckets.size());
                for (auto& [n, b] : s.store->buckets) {
                    all.push_back({n, b.created_ms});
                }
            }
            for (auto& [n, created_ms] : all) {
                if (!c.access_key.empty()) {
                    const s3::key* k = key_of(s, c.access_key.as_string_view());
                    if (!k || (access_to(*k, n) == access::none && !k->admin)) {
                        continue;
                    }
                }
                if (s.authorize) {
                    request_info i;
                    i.access_key = c.access_key;
                    i.operation = operation::list_buckets;
                    i.bucket = string(n);
                    i.client = r.remote_endpoint();
                    if (!s.authorize(i)) {
                        continue;
                    }
                }
                x.open("Bucket");
                x.leaf("Name", n);
                x.leaf("CreationDate", iso_time(time::datetime::from_unix_milli(created_ms, time::zone::utc())));
                x.close("Bucket");
            }
            x.close("Buckets");
            x.close("ListAllMyBucketsResult");
            answer_xml(w, x.s);
        }

        // rules-lint: ok short: a bucket's name
        async::task<expected<void, error>> make_bucket(tracked_ptr<ServerState> s, std::string name, bool versioning) noexcept {
            if (!valid_bucket(name)) {
                co_return unexpected(s3_error("InvalidBucketName", "The specified bucket is not valid.", 400));
            }
            // the bucket's stripe, which a removal of the same name holds
            // while its directory goes (after the store's lock): the
            // directory made here is never the one a removal takes
            auto& stripe = key_lock(*s, name, "");
            auto held = co_await stripe.scoped_lock();
            // the bucket and its description made before the lock (store.h:
            // StoreLockName), published under it
            // rules-lint: ok a new bucket's record, short
            BucketPlain b;
            b.name = name;
            b.created_ms = now_ms();
            b.versioning = versioning ? 1 : 0;
            // rules-lint: ok a new bucket's JSON, short
            std::string text = std::string(bucket_json(b).to_string().as_string_view());
            bool owned = false;
            {
                async::detail::SweepLock g(s->store->lock, StoreLockName);
                owned = s->store->buckets.count(name) != 0;
                if (!owned) {
                    s->store->buckets[name] = std::move(b);
                }
            }
            if (owned) {
                co_return unexpected(s3_error("BucketAlreadyOwnedByYou", "Your previous request to create the named bucket succeeded and you already own it.", 409));
            }
            if (!s->store->memory) {
                auto made = co_await io::async_mkdir_all(string(s->store->root + "/" + name));
                auto saved = made ? co_await save_bucket(s->store, name, text) : expected<void, io::error>(unexpected(made.error()));
                if (!saved) {
                    {
                        async::detail::SweepLock g(s->store->lock, StoreLockName);
                        s->store->buckets.erase(name);
                    }
                    co_return unexpected(s3_error("InternalError", "the storage refused the bucket", 500));
                }
            }
            co_return expected<void, error>();
        }

        // rules-lint: ok short: a bucket's name
        async::task<expected<void, error>> save_bucket_config(tracked_ptr<ServerState> s, std::string name) noexcept {
            // what the description holds copied under the lock (plain), the
            // description made after it
            // rules-lint: ok a bucket's rules (the configuration's limit), written to disk
            BucketPlain config;
            bool found = false;
            {
                async::detail::SweepLock g(s->store->lock, StoreLockName);
                if (BucketPlain* b = bucket_of(*s->store, name)) {
                    found = true;
                    config.created_ms = b->created_ms;
                    config.versioning = b->versioning;
                    config.rules = b->rules;
                }
            }
            if (!found) {
                co_return unexpected(no_such_bucket().make());
            }
            // rules-lint: ok a bucket's JSON, written to disk
            std::string text = std::string(bucket_json(config).to_string().as_string_view());
            auto saved = co_await save_bucket(s->store, name, text);
            if (!saved) {
                co_return unexpected(s3_error("InternalError", "the storage refused the bucket's configuration", 500));
            }
            co_return expected<void, error>();
        }

        // The caller holds the bucket's stripe (key_lock(s, name, "")), so
        // that a create of the same name cannot make its directory between
        // the index's erase and the directory's removal after the lock
        expected<void, error> remove_bucket(ServerState& s, const std::string& name) {
            Refusal no;
            {
                async::detail::SweepLock g(s.store->lock, StoreLockName);
                BucketPlain* b = bucket_of(*s.store, name);
                if (!b) {
                    no = no_such_bucket();
                } else if (!b->keys.empty() || !b->uploads.empty()) {
                    no = Refusal{"BucketNotEmpty", "The bucket you tried to delete is not empty", 409};
                } else {
                    s.store->buckets.erase(name);
                }
            }
            if (no) {
                return unexpected(no.make());
            }
            if (!s.store->memory) {
                (void)io::remove_all(string(s.store->root + "/" + name));   // after the lock (store.h: StoreLockName)
            }
            return expected<void, error>();
        }

        ListQuery list_query(const Ctx& c, bool v2, bool versions) {
            ListQuery q;
            q.v2 = v2;
            q.versions = versions;
            q.prefix = qv(c, "prefix");
            q.delimiter = qv(c, "delimiter");
            q.url_encode = qv(c, "encoding-type") == "url";
            size_t max = 1000;
            if (has(c, "max-keys")) {
                std::string m = qv(c, "max-keys");
                if (!m.empty() && m.size() < 7 && std::all_of(m.begin(), m.end(), [](char ch) { return ch >= '0' && ch <= '9'; })) {
                    max = std::min<size_t>(size_t(std::atoll(m.c_str())), 1000);
                }
            }
            q.max = max;
            if (versions) {
                q.after = qv(c, "key-marker");
                q.version_after = qv(c, "version-id-marker");
            } else if (v2) {
                std::string token = qv(c, "continuation-token");
                if (!token.empty()) {
                    auto d = encoding::base64::url.decode(string(token));
                    q.after = d ? std::string(reinterpret_cast<const char*>(d->data()), d->size()) : std::string();
                } else {
                    q.after = qv(c, "start-after");
                }
            } else {
                q.after = qv(c, "marker");
            }
            return q;
        }

        void list_walk(const BucketPlain& b, const ListQuery& q, ListPage& page) {
            const std::string& prefix = q.prefix;
            const std::string& delimiter = q.delimiter;
            const std::string& after = q.after;
            const std::string& version_after = q.version_after;
            const bool versions = q.versions;
            const size_t max = q.max;
            auto enc = [&](std::string_view k) { return q.url_encode ? sigv4::detail::uri_encoded(k, true) : std::string(k); };
            std::string& body = page.body;
            size_t& count = page.count;
            bool& truncated = page.truncated;
            std::string& last_key = page.last_key;
            std::string& last_version = page.last_version;
            std::string last_common;
            auto it = after.empty() ? b.keys.lower_bound(prefix) : b.keys.upper_bound(after);
            if (versions && !after.empty() && !version_after.empty()) {
                it = b.keys.lower_bound(after);
            }
            if (it != b.keys.end() && it->first < prefix) {
                it = b.keys.lower_bound(prefix);   // a marker before the prefix: the keys between not walked
            }
            // past every key under a common prefix at once (net-mail-cloud 18):
            // the walk goes on at the first key that does not start with cp,
            // so a page costs its entries, not the keys grouped under them
            auto past = [&](const std::string& cp) {
                std::string end = cp;
                while (!end.empty() && uint8_t(end.back()) == 0xFF) {
                    end.pop_back();
                }
                if (end.empty()) {
                    return std::prev(b.keys.end());
                }
                end.back() = char(uint8_t(end.back()) + 1);
                return std::prev(b.keys.lower_bound(end));   // the last key under cp: the loop's ++ steps off it
            };
            for (; it != b.keys.end(); ++it) {
                const std::string& k = it->first;
                if (k.compare(0, prefix.size(), prefix) != 0) {
                    if (k > prefix) {
                        break;
                    }
                    continue;
                }
                if (!delimiter.empty()) {
                    size_t d = k.find(delimiter, prefix.size());
                    if (d != std::string::npos) {
                        std::string cp = k.substr(0, d + delimiter.size());
                        if (cp == last_common || (!after.empty() && cp <= after && after.compare(0, cp.size(), cp) == 0)) {
                            it = past(cp);
                            continue;
                        }
                        if (count == max) {
                            truncated = true;
                            break;
                        }
                        last_common = cp;
                        XmlOut p;
                        p.s.clear();
                        p.open("CommonPrefixes");
                        p.leaf("Prefix", enc(cp));
                        p.close("CommonPrefixes");
                        body += p.s;
                        ++count;
                        last_key = cp;
                        last_version.clear();
                        it = past(cp);
                        continue;
                    }
                }
                const auto& vs = it->second;
                if (!versions) {
                    if (vs.empty() || vs.front().delete_marker) {
                        continue;
                    }
                    if (count == max) {
                        truncated = true;
                        break;
                    }
                    const Version& v = vs.front();
                    XmlOut o;
                    o.s.clear();
                    o.open("Contents");
                    o.leaf("Key", enc(k));
                    o.leaf("LastModified", iso_time(time::datetime::from_unix_milli(v.mtime_ms, time::zone::utc())));
                    o.leaf("ETag", etag_quoted(v.etag));
                    if (!v.checksum_alg.empty()) {
                        o.leaf("ChecksumAlgorithm", v.checksum_alg);
                        o.leaf("ChecksumType", v.checksum_type);
                    }
                    o.leaf("Size", std::to_string(v.size));
                    o.leaf("StorageClass", "STANDARD");
                    o.close("Contents");
                    body += o.s;
                    ++count;
                    last_key = k;
                    continue;
                }
                bool skipping = !version_after.empty() && k == after;
                for (size_t i = 0; i < vs.size(); ++i) {
                    const Version& v = vs[i];
                    if (skipping) {
                        if (v.id == version_after) {
                            skipping = false;
                        }
                        continue;
                    }
                    if (count == max) {
                        truncated = true;
                        break;
                    }
                    XmlOut o;
                    o.s.clear();
                    const char* tag = v.delete_marker ? "DeleteMarker" : "Version";
                    o.open(tag);
                    o.leaf("Key", enc(k));
                    o.leaf("VersionId", v.id);
                    o.leaf("IsLatest", i == 0 ? "true" : "false");
                    o.leaf("LastModified", iso_time(time::datetime::from_unix_milli(v.mtime_ms, time::zone::utc())));
                    if (!v.delete_marker) {
                        o.leaf("ETag", etag_quoted(v.etag));
                        if (!v.checksum_alg.empty()) {
                            o.leaf("ChecksumAlgorithm", v.checksum_alg);
                            o.leaf("ChecksumType", v.checksum_type);
                        }
                        o.leaf("Size", std::to_string(v.size));
                        o.leaf("StorageClass", "STANDARD");
                    }
                    o.close(tag);
                    body += o.s;
                    ++count;
                    last_key = k;
                    last_version = v.id;
                }
                if (truncated) {
                    break;
                }
            }
        }

        std::string list_finish(std::string_view bucket, const Ctx& c, const ListQuery& q, const ListPage& page) {
            auto enc = [&](std::string_view k) { return q.url_encode ? sigv4::detail::uri_encoded(k, true) : std::string(k); };
            const bool versions = q.versions;
            const bool v2 = q.v2;
            const bool truncated = page.truncated;
            const std::string& after = q.after;
            const std::string& version_after = q.version_after;
            const std::string& last_key = page.last_key;
            const std::string& last_version = page.last_version;
            const size_t count = page.count;
            XmlOut x;
            const char* root = versions ? "ListVersionsResult" : "ListBucketResult";
            x.open(root, true);
            x.leaf("Name", bucket);
            x.leaf("Prefix", enc(q.prefix));
            if (!q.delimiter.empty()) {
                x.leaf("Delimiter", enc(q.delimiter));
            }
            x.leaf("MaxKeys", std::to_string(q.max));
            if (q.url_encode) {
                x.leaf("EncodingType", "url");
            }
            x.leaf("IsTruncated", truncated ? "true" : "false");
            if (versions) {
                x.leaf("KeyMarker", enc(after));
                x.leaf("VersionIdMarker", version_after);
                if (truncated) {
                    x.leaf("NextKeyMarker", enc(last_key));
                    x.leaf("NextVersionIdMarker", last_version);
                }
            } else if (v2) {
                x.leaf("KeyCount", std::to_string(count));
                if (has(c, "continuation-token")) {
                    x.leaf("ContinuationToken", qv(c, "continuation-token"));
                }
                if (has(c, "start-after")) {
                    x.leaf("StartAfter", enc(qv(c, "start-after")));
                }
                if (truncated) {
                    std::string_view lk = last_key;
                    x.leaf("NextContinuationToken", encoding::base64::url.encode(span<const byte>(reinterpret_cast<const byte*>(lk.data()), lk.size())).as_string_view());
                }
            } else {
                x.leaf("Marker", enc(after));
                if (truncated) {
                    x.leaf("NextMarker", enc(last_key));
                }
            }
            x.s += page.body;
            x.close(root);
            return x.s;
        }

        std::string list_xml(StoreState& st, const BucketPlain& b, const Ctx& c, bool v2, bool versions) {
            (void)st;
            const ListQuery q = list_query(c, v2, versions);
            ListPage page;
            list_walk(b, q, page);
            return list_finish(b.name, c, q, page);
        }

        std::string uploads_xml(const BucketPlain& b, const Ctx& c) {
            const std::string prefix = qv(c, "prefix");
            const std::string key_marker = qv(c, "key-marker");
            const std::string id_marker = qv(c, "upload-id-marker");
            std::vector<const UploadPlain*> all;   // plain: made under the store's lock (StoreLockName)
            for (auto& [id, u] : b.uploads) {
                if (u.key.compare(0, prefix.size(), prefix) != 0) {
                    continue;
                }
                if (!key_marker.empty() && (u.key < key_marker || (u.key == key_marker && (id_marker.empty() || u.id <= id_marker)))) {
                    continue;
                }
                all.push_back(&u);
            }
            std::sort(all.begin(), all.end(), [](const UploadPlain* a, const UploadPlain* d) { return a->key != d->key ? a->key < d->key : a->id < d->id; });
            const size_t max = 1000;
            XmlOut x;
            x.open("ListMultipartUploadsResult", true);
            x.leaf("Bucket", b.name);
            x.leaf("KeyMarker", key_marker);
            x.leaf("UploadIdMarker", id_marker);
            x.leaf("Prefix", prefix);
            x.leaf("MaxUploads", std::to_string(max));
            const bool truncated = all.size() > max;
            if (truncated) {
                x.leaf("NextKeyMarker", all[max - 1]->key);
                x.leaf("NextUploadIdMarker", all[max - 1]->id);
            }
            x.leaf("IsTruncated", truncated ? "true" : "false");
            for (size_t i = 0; i < std::min(all.size(), max); ++i) {
                x.open("Upload");
                x.leaf("Key", all[i]->key);
                x.leaf("UploadId", all[i]->id);
                x.leaf("Initiated", iso_time(time::datetime::from_unix_milli(all[i]->initiated_ms, time::zone::utc())));
                x.leaf("StorageClass", "STANDARD");
                x.close("Upload");
            }
            x.close("ListMultipartUploadsResult");
            return x.s;
        }

        void version_fields(net::http::response_writer& w, const Version& v, bool versioned, const Ctx& c) {
            w.set_header("ETag", string(etag_quoted(v.etag)));
            w.headers().set_date("Last-Modified", time::datetime::from_unix_milli(v.mtime_ms, time::zone::utc()));
            w.set_header("Accept-Ranges", "bytes");
            auto pick = [&](const char* q, const std::string& stored) { return has(c, q) ? qv(c, q) : stored; };
            std::string type = pick("response-content-type", v.content_type);
            w.set_header("Content-Type", type.empty() ? string("binary/octet-stream") : string(type));
            auto put = [&](const char* name, const std::string& value) {
                if (!value.empty()) {
                    w.set_header(string(name), string(value));
                }
            };
            put("Cache-Control", pick("response-cache-control", v.cache_control));
            put("Content-Disposition", pick("response-content-disposition", v.content_disposition));
            put("Content-Encoding", pick("response-content-encoding", v.content_encoding));
            put("Content-Language", pick("response-content-language", v.content_language));
            put("Expires", pick("response-expires", v.expires));
            for (auto& [n, val] : v.metadata) {
                w.set_header(string("x-amz-meta-" + n), string(val));
            }
            if (versioned) {
                w.set_header("x-amz-version-id", string(v.id));
            }
            if (v.sse.kind == 1) {
                w.set_header("x-amz-server-side-encryption", "AES256");
            } else if (v.sse.kind == 2) {
                w.set_header("x-amz-server-side-encryption-customer-algorithm", "AES256");
                w.set_header("x-amz-server-side-encryption-customer-key-MD5", string(v.sse.key_md5));
            }
        }

        optional<error> conditions(const net::http::request& r, const Version& v, const char* prefix) {
            auto field = [&](const char* name) { return r.header(string(std::string(prefix) + name)); };
            auto etag_matches = [&](std::string_view list) {
                size_t at = 0;
                while (at <= list.size()) {
                    size_t comma = list.find(',', at);
                    std::string_view item = mail_trim(list.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at));
                    if (item == "*" || unquoted(item) == v.etag) {
                        return true;
                    }
                    if (comma == std::string_view::npos) {
                        break;
                    }
                    at = comma + 1;
                }
                return false;
            };
            const int64_t mtime = v.mtime_ms / 1000;
            string im = field("If-Match");
            string inm = field("If-None-Match");
            if (!im.empty() && !etag_matches(im.as_string_view())) {
                return s3_error("PreconditionFailed", "At least one of the pre-conditions you specified did not hold", 412);
            }
            if (im.empty()) {
                if (auto t = r.headers().date(string(std::string(prefix) + "If-Unmodified-Since")); t && mtime > t->unix_seconds()) {
                    return s3_error("PreconditionFailed", "At least one of the pre-conditions you specified did not hold", 412);
                }
            }
            if (!inm.empty()) {
                if (etag_matches(inm.as_string_view())) {
                    return s3_error(*prefix ? "PreconditionFailed" : "NotModified", "Not Modified", *prefix ? 412 : 304);
                }
            } else if (auto t = r.headers().date(string(std::string(prefix) + "If-Modified-Since")); t && mtime <= t->unix_seconds()) {
                return s3_error(*prefix ? "PreconditionFailed" : "NotModified", "Not Modified", *prefix ? 412 : 304);
            }
            return nullopt;
        }

        expected<optional<pair<uint64_t, uint64_t>>, error> range_of(std::string_view h, uint64_t size) {
            using R = optional<pair<uint64_t, uint64_t>>;
            if (h.empty()) {
                return R();
            }
            if (h.substr(0, 6) != "bytes=" || h.find(',') != std::string_view::npos) {
                return R();
            }
            h.remove_prefix(6);
            size_t dash = h.find('-');
            if (dash == std::string_view::npos) {
                return R();
            }
            auto num = [](std::string_view s, uint64_t& out) {
                if (s.empty() || s.size() > 19) {
                    return false;
                }
                out = 0;
                for (char c : s) {
                    if (c < '0' || c > '9') {
                        return false;
                    }
                    out = out * 10 + uint64_t(c - '0');
                }
                return true;
            };
            uint64_t a = 0, b = 0;
            std::string_view sa = mail_trim(h.substr(0, dash)), sb = mail_trim(h.substr(dash + 1));
            if (sa.empty()) {
                if (!num(sb, b) || b == 0) {
                    return R();
                }
                if (size == 0) {
                    return unexpected(s3_error("InvalidRange", "The requested range is not satisfiable", 416));
                }
                b = std::min(b, size);
                return R(pair<uint64_t, uint64_t>(size - b, size - 1));
            }
            if (!num(sa, a)) {
                return R();
            }
            if (sb.empty()) {
                b = size ? size - 1 : 0;
            } else if (!num(sb, b) || b < a) {
                return R();
            }
            if (a >= size) {
                return unexpected(s3_error("InvalidRange", "The requested range is not satisfiable", 416));
            }
            b = std::min(b, size - 1);
            return R(pair<uint64_t, uint64_t>(a, b));
        }

        async::task<bool> pump(io::reader in, net::http::response_writer w, uint64_t n) noexcept {
            vector<byte> buf;   // managed: the reads are given a slice with its owner (DESIGN 825)
            sgcl::detail::VectorOverwrite::resize(buf, size_t(std::clamp<uint64_t>(n, 1, 256 * 1024)));   // only the bytes a read wrote are written
            while (n > 0) {
                size_t want = size_t(std::min<uint64_t>(n, buf.size()));
                size_t got = 0;
                while (got < want) {
                    auto r = co_await in.async_read(buf.as_slice(got, want - got));
                    if (!r || *r == 0) {
                        co_return false;
                    }
                    got += *r;
                }
                w.write(std::string_view(reinterpret_cast<const char*>(buf.data()), got));   // the text form: the bytes where they lie
                auto f = co_await w.async_flush();
                if (!f) {
                    co_return false;
                }
                n -= got;
            }
            co_return true;
        }

        void checksum_fields(net::http::response_writer& w, const Version& v) {
            checksum alg = checksum_named(v.checksum_alg);
            if (alg == checksum::none || v.checksum.empty()) {
                return;
            }
            w.set_header(string(checksum_field(alg)), string(v.checksum));
            w.set_header("x-amz-checksum-type", string(v.checksum_type.empty() ? std::string("FULL_OBJECT") : v.checksum_type));
        }

        async::task<> get_object(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept {
            // The version and what the answer takes of it, in a scope that
            // ends before the first suspension: a version holds the peer's
            // texts (its key, its fields), copied under the lock, and the
            // frame keeps only the reader made of it (DESIGN 1429)
            io::reader body;
            string file;        // a whole plain file of one blob, sent as the file itself (sendfile)
            uint64_t first = 0, last1 = 0, one_size = 0;
            {
                Version v;
                bool versioned = false;
                Refusal no;
                const std::string_view id = qview(c, "versionId");
                {
                    async::detail::SweepLock g(s->store->lock, StoreLockName);
                    BucketPlain* b = bucket_of(*s->store, c.bucket);
                    const Version* found = nullptr;
                    if (b) {
                        versioned = b->versioning != 0;
                        found = id.empty() ? nullptr : version_of_id(*b, c.key, id);
                        if (id.empty()) {
                            auto it = b->keys.find(std::string_view(c.key));
                            if (it != b->keys.end() && !it->second.empty()) {
                                found = &it->second.front();
                            }
                        }
                    }
                    if (!b) {
                        no = no_such_bucket();
                    } else if (!found) {
                        no = id.empty() ? no_such_key() : no_such_version();
                    } else {
                        v = *found;   // plain: copied under the lock
                    }
                }
                if (no) {
                    answer_error(w, c, no.make());
                    co_return;
                }
                if (v.delete_marker) {
                    w.set_header("x-amz-delete-marker", "true");
                    if (versioned) {
                        w.set_header("x-amz-version-id", string(v.id));
                    }
                    bool asked = has(c, "versionId");
                    answer_error(w, c, asked ? s3_error("MethodNotAllowed", "The specified method is not allowed against this resource.", 405) : s3_error("NoSuchKey", "The specified key does not exist.", 404));
                    co_return;
                }
                if (auto e = conditions(r, v)) {
                    if (e->status() == 304) {
                        w.set_header("ETag", string(etag_quoted(v.etag)));
                        w.set_status(304);
                        co_return;
                    }
                    answer_error(w, c, *e);
                    co_return;
                }
                auto key = read_key(*s, r, c.bucket, v);
                if (!key) {
                    answer_error(w, c, key.error());
                    co_return;
                }
                auto range = range_of(r.header("Range").as_string_view(), v.size);
                if (!range) {
                    w.set_header("Content-Range", string("bytes */" + std::to_string(v.size)));
                    answer_error(w, c, range.error());
                    co_return;
                }
                // ?partNumber=N: the bytes of that part of a multipart object (of
                // a single-part one, 1 is the whole), its checksum when asked
                optional<size_t> part;
                if (std::string pn = qv(c, "partNumber"); !pn.empty() || has(c, "partNumber")) {
                    if (*range) {
                        answer_error(w, c, s3_error("InvalidRequest", "Cannot specify both Range header and partNumber query parameter", 400));
                        co_return;
                    }
                    int number = pn.size() > 5 || pn.find_first_not_of("0123456789") != std::string::npos ? 0 : std::atoi(pn.c_str());
                    if (number < 1 || number > 10000) {
                        answer_error(w, c, s3_error("InvalidArgument", "Part number must be an integer between 1 and 10000, inclusive", 400));
                        co_return;
                    }
                    if (size_t(number) > std::max<size_t>(v.segments.size(), 1)) {
                        w.set_header("Content-Range", string("bytes */" + std::to_string(v.size)));
                        answer_error(w, c, s3_error("InvalidPartNumber", "The requested partnumber is not satisfiable", 416));
                        co_return;
                    }
                    part = size_t(number - 1);
                }
                version_fields(w, v, versioned, c);
                const bool sums = mail_iequal(sigv4::detail::header_value(r.header("x-amz-checksum-mode").as_string_view()), "ENABLED");
                if (sums && !*range && !part) {
                    checksum_fields(w, v);   // of the whole object: never with a range's bytes
                }
                first = 0;
                last1 = v.size;
                if (part) {
                    const bool multipart = v.etag.find('-') != std::string::npos;
                    if (multipart) {
                        for (size_t i = 0; i < *part; ++i) {
                            first += v.segments[i].size;
                        }
                        last1 = first + v.segments[*part].size;
                        w.set_header("x-amz-mp-parts-count", string(std::to_string(v.segments.size())));
                        if (sums && *part < v.part_checksums.size() && !v.part_checksums[*part].empty()) {
                            checksum alg = checksum_named(v.checksum_alg);   // the parts' are of the object's algorithm
                            if (alg != checksum::none) {
                                w.set_header(string(checksum_field(alg)), string(v.part_checksums[*part]));
                                w.set_header("x-amz-checksum-type", string(v.checksum_type));
                            }
                        }
                    } else if (sums) {
                        checksum_fields(w, v);   // part 1 of a single-part object: the object
                    }
                    w.set_status(206);
                    w.set_header("Content-Range", string("bytes " + std::to_string(first) + "-" + std::to_string(last1 == first ? first : last1 - 1) + "/" + std::to_string(v.size)));
                } else if (*range) {
                    first = (*range)->first;
                    last1 = (*range)->second + 1;
                    w.set_status(206);
                    w.set_header("Content-Range", string("bytes " + std::to_string(first) + "-" + std::to_string(last1 - 1) + "/" + std::to_string(v.size)));
                }
                w.set_header("Content-Length", string(std::to_string(last1 - first)));
                if (c.head || last1 == first) {
                    co_return;
                }
                if (!*range && !*key && v.segments.size() == 1 && !s->store->memory) {
                    file = string(s->store->root + "/" + v.segments[0].blob);
                    one_size = v.segments[0].size;
                } else {
                    body = object_reader(s->store, v, std::move(*key), first, last1);
                }
            }
            if (!file.empty()) {
                auto f = co_await io::async_open(file);
                if (f) {
                    w.headers().erase("Content-Length");
                    w.write(*f);
                    co_return;
                }
                // the file read through the store's reader: its one segment
                // made again of the path (a plain blob: no nonce)
                {
                    Version one;
                    one.segments.push_back(Segment{std::string(file.as_string_view().substr(s->store->root.size() + 1)), one_size, std::string()});
                    body = object_reader(s->store, one, nullopt, first, last1);
                }
            }
            (void)co_await pump(std::move(body), w, last1 - first);
        }

        Version proto_of(const net::http::request& r, std::string_view key) {
            Version v;
            v.key = std::string(key);
            v.content_type = std::string(r.header("Content-Type").as_string_view());
            v.cache_control = std::string(r.header("Cache-Control").as_string_view());
            v.content_disposition = std::string(r.header("Content-Disposition").as_string_view());
            std::string enc(r.header("Content-Encoding").as_string_view());
            // aws-chunked is the transfer's, not the object's
            if (enc == "aws-chunked") {
                enc.clear();
            } else if (enc.rfind("aws-chunked,", 0) == 0) {
                enc = std::string(mail_trim(std::string_view(enc).substr(12)));
            }
            v.content_encoding = enc;
            v.content_language = std::string(r.header("Content-Language").as_string_view());
            v.expires = std::string(r.header("Expires").as_string_view());
            for (auto f : r.headers()) {
                std::string n = sigv4::detail::lowered(f.first.as_string_view());
                if (meta_field(n)) {
                    v.metadata.push_back({n.substr(11), std::string(f.second.as_string_view())});
                }
            }
            return v;
        }

        size_t meta_bytes(const net::http::request& r) noexcept {
            size_t total = 0;
            for (auto f : r.headers()) {
                std::string_view n = f.first.as_string_view();
                if (n.size() > 11 && mail_iequal(n.substr(0, 11), "x-amz-meta-")) {
                    total += n.size() - 11 + f.second.as_string_view().size();
                }
            }
            return total;
        }

        std::string meta_size_check(const Version& v) {
            size_t total = 0;
            for (auto& [n, val] : v.metadata) {
                total += n.size() + val.size();
            }
            return total > MetaBytesMax ? "Your metadata headers exceed the maximum allowed metadata size." : "";
        }

        async::task<> put_object(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept {
            // the metadata's size checked from the head before the body is
            // read; the version made of the head after it, so no copy of the
            // peer's fields stays in the frame across the body's read
            // (DESIGN 1429)
            if (meta_bytes(r) > MetaBytesMax) {
                answer_error(w, c, error(string("MetadataTooLarge"), string("Your metadata headers exceed the maximum allowed metadata size."), 400));
                co_return;
            }
            auto sse = write_sse(*s, r, c.bucket, c.key);
            if (!sse) {
                answer_error(w, c, sse.error());
                co_return;
            }
            if (!bucket_exists(*s->store, c.bucket)) {
                answer_error(w, c, no_such_bucket().make());
                co_return;
            }
            // rules-lint: ok short: a directory
            std::string dir = s->store->memory ? std::string() : key_dir(*s->store, c.bucket, c.key).substr(s->store->root.size() + 1);
            // a copy for the blob's writer, by name: the ETag of SSE-C wants the key after the body (etag_of)
            auto got = co_await receive(s, c, r, dir, clone_key(sse->data_key), s->max_object);
            if (!got) {
                answer_error(w, c, got.error());
                co_return;
            }
            // rules-lint: ok made after the body's read and moved into commit at its await, the one suspension of its scope after it
            Version v = proto_of(r, c.key);
            v.size = got->size;
            v.etag = etag_of(got->md5, *sse);
            v.mtime_ms = now_ms();
            v.sse = sse->info;
            v.segments.push_back(got->segment);
            v.access_key = std::string(c.access_key.as_string_view());
            if (got->alg != checksum::none) {
                v.checksum_alg = std::string(to_string(got->alg).as_string_view());
                v.checksum = got->checksum_base64;
                v.checksum_type = "FULL_OBJECT";
            }
            auto done = co_await commit(s, plain(c.bucket), std::move(v), std::string(r.header("If-None-Match").as_string_view()), std::string(r.header("If-Match").as_string_view()));
            if (!done) {
                drop_blob(*s->store, got->segment);
                answer_error(w, c, done.error());
                co_return;
            }
            w.set_header("ETag", string(etag_quoted(done->etag)));
            if (done->id != "null") {
                w.set_header("x-amz-version-id", string(done->id));
            }
            checksum_fields(w, *done);
            if (done->sse.kind == 1) {
                w.set_header("x-amz-server-side-encryption", "AES256");
            } else if (done->sse.kind == 2) {
                w.set_header("x-amz-server-side-encryption-customer-algorithm", "AES256");
                w.set_header("x-amz-server-side-encryption-customer-key-MD5", string(done->sse.key_md5));
            }
            w.set_status(200);
        }

        bool copy_source_of(std::string_view h, std::string& bucket, std::string& key, std::string& version) {
            std::string d = sigv4::detail::percent_decoded(h);
            std::string_view v = d;
            size_t q = v.find("?versionId=");
            if (q != std::string_view::npos) {
                version = std::string(v.substr(q + 11));
                v = v.substr(0, q);
            }
            if (!v.empty() && v.front() == '/') {
                v.remove_prefix(1);
            }
            size_t slash = v.find('/');
            if (slash == std::string_view::npos || slash == 0 || slash + 1 == v.size()) {
                return false;
            }
            bucket = std::string(v.substr(0, slash));
            key = std::string(v.substr(slash + 1));
            return true;
        }

        expected<Version, error> copy_source_version(ServerState& s, const Ctx& c, const net::http::request& r, std::string& bucket, std::string& key) {
            std::string version;
            if (!copy_source_of(r.header("x-amz-copy-source").as_string_view(), bucket, key, version)) {
                return unexpected(s3_error("InvalidArgument", "Copy Source must mention the source bucket and key: sourcebucket/sourcekey", 400));
            }
            if (!allowed(s, c, operation::get_object, bucket, key, version, r)) {
                return unexpected(s3_error("AccessDenied", "Access Denied", 403));
            }
            Version v;
            Refusal no;
            {
                async::detail::SweepLock g(s.store->lock, StoreLockName);
                BucketPlain* b = bucket_of(*s.store, bucket);
                const Version* found = !b ? nullptr : version.empty() ? current(*b, key) : version_of_id(*b, key, version);
                if (!b) {
                    no = no_such_bucket();
                } else if (!found || found->delete_marker) {
                    no = version.empty() ? no_such_key() : no_such_version();
                } else {
                    v = *found;   // plain: copied under the lock, its conditions read after it
                }
            }
            if (no) {
                return unexpected(no.make());
            }
            if (auto e = conditions(r, v, "x-amz-copy-source-")) {
                return unexpected(*e);
            }
            return v;
        }

        async::task<> copy_object(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept {
            // rules-lint: ok short: a source bucket's name and key
            std::string src_bucket, src_key;
            auto src = copy_source_version(*s, c, r, src_bucket, src_key);
            if (!src) {
                answer_error(w, c, src.error());
                co_return;
            }
            auto src_key_material = read_key(*s, r, src_bucket, *src, true);
            if (!src_key_material) {
                answer_error(w, c, src_key_material.error());
                co_return;
            }
            const bool replace = sigv4::detail::lowered(r.header("x-amz-metadata-directive").as_string_view()) == "replace";
            if (!replace && src_bucket == std::string_view(c.bucket) && src_key == std::string_view(c.key) && r.header("x-amz-server-side-encryption").empty() && r.header("x-amz-server-side-encryption-customer-algorithm").empty()) {
                answer_error(w, c, s3_error("InvalidRequest", "This copy request is illegal because it is trying to copy an object to itself without changing the object's metadata, storage class, website redirect location or encryption attributes.", 400));
                co_return;
            }
            // rules-lint: ok the copy's version (the source's fields, or the request head's with the metadata within MetaBytesMax), across
            // the store's waits alone (blob_begin, the source's reads, blob_write, blob_finish: the file system and the blocking pool, which
            // no peer holds open; the peer's body is not read), and moved into commit at its await
            Version v = replace ? proto_of(r, c.key) : *src;
            v.key = plain(c.key);
            v.segments.clear();
            auto sse = write_sse(*s, r, c.bucket, c.key);
            if (!sse) {
                answer_error(w, c, sse.error());
                co_return;
            }
            // rules-lint: ok short: a directory
            std::string dir = s->store->memory ? std::string() : key_dir(*s->store, c.bucket, c.key).substr(s->store->root.size() + 1);
            auto bw = co_await blob_begin(s->store, dir, clone_key(sse->data_key));   // a copy by name: etag_of reads the key after
            if (!bw) {
                answer_error(w, c, s3_error("InternalError", "the storage refused the write", 500));
                co_return;
            }
            crypto::md5 md5;
            // the copy's checksum: of the algorithm asked, else of the source's, over the whole copy
            checksum alg = src->checksum_alg.empty() ? checksum::crc64nvme : checksum_named(src->checksum_alg);
            if (std::string_view asked = r.header("x-amz-checksum-algorithm").as_string_view(); !asked.empty()) {
                alg = checksum_named(sigv4::detail::header_value(asked));
                if (alg == checksum::none) {
                    blob_abandon(**bw);
                    answer_error(w, c, s3_error("InvalidRequest", "Checksum algorithm provided is unsupported.", 400));
                    co_return;
                }
            }
            // the reader takes the source's key only once the request is known good: a 400 above drops no reader
            // holding a key (RULES 3.17)
            io::reader in = object_reader(s->store, *src, std::move(*src_key_material), 0, src->size);
            Checksummer sum(alg);
            vector<byte> buf;   // managed: the reads are given a slice with its owner, which the write keeps (DESIGN 825)
            sgcl::detail::VectorOverwrite::resize(buf, 256 * 1024);   // only the bytes a read wrote are used
            for (;;) {
                auto n = co_await in.async_read(buf.as_slice());
                if (!n) {
                    blob_abandon(**bw);
                    answer_error(w, c, s3_error("InternalError", "the source could not be read", 500));
                    co_return;
                }
                if (*n == 0) {
                    break;
                }
                const slice<const byte> got = buf.as_slice(0, *n);
                md5.update(got);
                sum.update(got);
                if (!co_await blob_write(*bw, got)) {
                    blob_abandon(**bw);
                    answer_error(w, c, s3_error("InternalError", "the storage refused the write", 500));
                    co_return;
                }
            }
            auto seg = co_await blob_finish(*bw);
            if (!seg) {
                answer_error(w, c, s3_error("InternalError", "the storage refused the write", 500));
                co_return;
            }
            auto digest = md5.value();
            std::array<unsigned char, 16> m;
            std::memcpy(m.data(), digest.data(), 16);
            // one segment written: an object of one part, its ETag the MD5 of
            // the copy and no part's checksum of the source's kept, whatever
            // the source's parts were (net-mail-cloud 14: a "-N" ETag and the
            // source's part checksums made ?partNumber=1 answer the whole
            // object with part 1's checksum)
            // rules-lint: ok K6: an ETag, public
            v.etag = etag_of(m, *sse);
            v.part_checksums.clear();
            v.mtime_ms = now_ms();
            v.sse = sse->info;
            v.segments.push_back(*seg);
            v.delete_marker = false;
            v.access_key = std::string(c.access_key.as_string_view());
            v.checksum_alg = std::string(to_string(alg).as_string_view());
            v.checksum = alg == checksum::none ? std::string() : sum.base64();
            v.checksum_type = alg == checksum::none ? std::string() : std::string("FULL_OBJECT");
            auto done = co_await commit(s, plain(c.bucket), std::move(v), std::string(), std::string());
            if (!done) {
                drop_blob(*s->store, *seg);
                answer_error(w, c, done.error());
                co_return;
            }
            if (done->id != "null") {
                w.set_header("x-amz-version-id", string(done->id));
            }
            if (!src->id.empty() && src->id != "null") {
                w.set_header("x-amz-copy-source-version-id", string(src->id));
            }
            XmlOut x;
            x.open("CopyObjectResult", true);
            x.leaf("LastModified", iso_time(time::datetime::from_unix_milli(done->mtime_ms, time::zone::utc())));
            x.leaf("ETag", etag_quoted(done->etag));
            if (!done->checksum.empty()) {
                x.leaf("Checksum" + done->checksum_alg, done->checksum);
                x.leaf("ChecksumType", done->checksum_type);
            }
            x.close("CopyObjectResult");
            answer_xml(w, x.s);
        }

        async::task<> delete_object(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept {
            // rules-lint: ok a version id from the request, across the key's lock and the store's file I/O, which no peer holds
            std::string id = qv(c, "versionId");
            int versioning = 0;
            bool exists = false;
            {
                async::detail::SweepLock g(s->store->lock, StoreLockName);
                if (BucketPlain* b = bucket_of(*s->store, c.bucket)) {
                    exists = true;
                    versioning = b->versioning;
                }
            }
            if (!exists) {
                answer_error(w, c, no_such_bucket().make());
                co_return;
            }
            if (!id.empty()) {
                bool marker = false;
                {
                    async::detail::SweepLock g(s->store->lock, StoreLockName);
                    BucketPlain* b = bucket_of(*s->store, c.bucket);
                    const Version* v = b ? version_of_id(*b, c.key, id) : nullptr;
                    marker = v && v->delete_marker;
                }
                (void)co_await drop_version(s, plain(c.bucket), plain(c.key), id, event::kind::removed, std::string(c.access_key.as_string_view()));
                w.set_header("x-amz-version-id", string(id));
                if (marker) {
                    w.set_header("x-amz-delete-marker", "true");
                }
                w.set_status(204);
                co_return;
            }
            if (versioning == 0) {
                (void)co_await drop_version(s, plain(c.bucket), plain(c.key), "null", event::kind::removed, std::string(c.access_key.as_string_view()));
                w.set_status(204);
                co_return;
            }
            // a versioned (or suspended) bucket: a delete marker
            // rules-lint: ok a delete marker, short
            Version m;
            m.key = plain(c.key);
            m.delete_marker = true;
            m.mtime_ms = now_ms();
            m.access_key = std::string(c.access_key.as_string_view());
            auto done = co_await commit(s, plain(c.bucket), std::move(m), std::string(), std::string());
            if (!done) {
                answer_error(w, c, done.error());
                co_return;
            }
            w.set_header("x-amz-delete-marker", "true");
            w.set_header("x-amz-version-id", string(done->id));
            w.set_status(204);
        }

        async::task<> delete_objects(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept {
            // the body guarded by Content-MD5 or a checksum, each checked
            auto want = wanted_checksum(r, checksum::none);
            if (!want) {
                answer_error(w, c, want.error());
                co_return;
            }
            if (r.header("Content-MD5").empty() && want->value.empty()) {
                answer_error(w, c, s3_error("InvalidRequest", "Missing required header for this request: Content-MD5", 400));
                co_return;
            }
            auto body = co_await io::async_read_all(io::limit_reader(r.body(), 2 << 20));
            if (!body) {
                answer_error(w, c, s3_error("IncompleteBody", "the body could not be read", 400));
                co_return;
            }
            if (!want->value.empty()) {
                Checksummer sum(want->alg);
                sum.update(slice<const byte>(*body));
                if (checksum_raw(want->alg, want->value) != sum.raw()) {
                    answer_error(w, c, bad_checksum(want->alg));
                    co_return;
                }
            }
            std::string_view cmd5 = r.header("Content-MD5").as_string_view();
            if (!cmd5.empty()) {
                auto want = encoding::base64::standard.decode(string(cmd5));
                auto d = crypto::md5::of(slice<const byte>(*body));
                if (!want || want->size() != 16 || !std::equal(want->begin(), want->end(), reinterpret_cast<const byte*>(d.data()))) {
                    answer_error(w, c, s3_error("BadDigest", "The Content-MD5 you specified did not match what we received.", 400));
                    co_return;
                }
            }
            auto doc = encoding::xml::parse(string(std::string_view(reinterpret_cast<const char*>(body->data()), body->size())), {.keep_whitespace = true});
            if (!doc || doc->local_name().as_string_view() != "Delete") {
                answer_error(w, c, s3_error("MalformedXML", "The XML you provided was not well-formed or did not validate against our published schema.", 400));
                co_return;
            }
            const bool quiet = text_of(*doc, "Quiet") == "true";
            // rules-lint: ok the answer's XML, an entry per object the body named (at most 1000, the body within 2 MiB), across the
            // removals' waits alone (the key's lock, which another request's commit holds only over the store's file I/O, and that I/O on
            // the blocking pool; emit's queue the program's): the peer's body is read whole before, no suspension waits for the peer
            XmlOut x;
            x.open("DeleteResult", true);
            size_t count = 0;
            for (auto o : doc->children("Object")) {
                if (++count > 1000) {
                    answer_error(w, c, s3_error("MalformedXML", "More than 1000 keys", 400));
                    co_return;
                }
                // rules-lint: ok short: a key (at most 1024 bytes)
                std::string k = exact_of(o, "Key");
                // rules-lint: ok a version id from the request's body, across the key's lock and the store's file I/O, which no peer holds
                std::string id = exact_of(o, "VersionId");
                // a key no other request could name (empty, past 1024
                // bytes, a segment "." or ".."): that object's error, as the
                // other objects go on (net-mail-cloud 17)
                if (!valid_key(k)) {
                    x.open("Error");
                    x.leaf("Key", k);
                    if (!id.empty()) {
                        x.leaf("VersionId", id);
                    }
                    x.leaf("Code", "InvalidArgument");
                    x.leaf("Message", "A key of 1 to 1024 bytes without a segment \".\" or \"..\"");
                    x.close("Error");
                    continue;
                }
                if (!allowed(*s, c, operation::remove_object, c.bucket, k, id, r)) {
                    x.open("Error");
                    x.leaf("Key", k);
                    if (!id.empty()) {
                        x.leaf("VersionId", id);
                    }
                    x.leaf("Code", "AccessDenied");
                    x.leaf("Message", "Access Denied");
                    x.close("Error");
                    continue;
                }
                // the removal as DeleteObject makes it
                int versioning = 0;
                {
                    async::detail::SweepLock g(s->store->lock, StoreLockName);
                    if (BucketPlain* b = bucket_of(*s->store, c.bucket)) {
                        versioning = b->versioning;
                    }
                }
                // rules-lint: ok short: a version id
                std::string marker_id;
                if (!id.empty()) {
                    (void)co_await drop_version(s, plain(c.bucket), k, id, event::kind::removed, std::string(c.access_key.as_string_view()));
                } else if (versioning == 0) {
                    (void)co_await drop_version(s, plain(c.bucket), k, "null", event::kind::removed, std::string(c.access_key.as_string_view()));
                } else {
                    // rules-lint: ok a delete marker, short
                    Version m;
                    m.key = k;
                    m.delete_marker = true;
                    m.mtime_ms = now_ms();
                    m.access_key = std::string(c.access_key.as_string_view());
                    auto done = co_await commit(s, plain(c.bucket), std::move(m), std::string(), std::string());
                    if (done) {
                        marker_id = done->id;
                    }
                }
                if (!quiet) {
                    x.open("Deleted");
                    x.leaf("Key", k);
                    if (!id.empty()) {
                        x.leaf("VersionId", id);
                    }
                    if (!marker_id.empty()) {
                        x.leaf("DeleteMarker", "true");
                        x.leaf("DeleteMarkerVersionId", marker_id);
                    }
                    x.close("Deleted");
                }
            }
            x.close("DeleteResult");
            answer_xml(w, x.s);
        }

        // Run by the sweep too, when the complete's frame is abandoned
        // (DESIGN 597): the server's state may then die in the same sweep,
        // destroyed already, and is left alone; its upload goes with it
        // and nothing waits for the claim (core README, The rules, 5;
        // DESIGN 675)
        CompletingClaim::~CompletingClaim() {
            if (!held || sgcl::detail::dies_in_sweep(&s)) {
                return;
            }
            auto store = s.store.if_alive();
            if (!store) {
                return;
            }
            async::detail::SweepLock g(store->lock, StoreLockName);
            if (BucketPlain* b = bucket_of(*store, c.bucket)) {
                if (auto it = b->uploads.find(qview(c, "uploadId")); it != b->uploads.end()) {
                    it->second.completing = false;
                }
            }
        }

        async::task<> create_upload(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept {
            // rules-lint: ok the upload's prototype (the request head's fields, the metadata within MetaBytesMax), across save_upload's
            // write of upload.json alone (the file system's wait on the blocking pool, which no peer holds)
            Version proto = proto_of(r, c.key);
            if (auto m = meta_size_check(proto); !m.empty()) {
                answer_error(w, c, error(string("MetadataTooLarge"), string(m), 400));
                co_return;
            }
            auto sse = write_sse(*s, r, c.bucket, c.key);
            if (!sse) {
                answer_error(w, c, sse.error());
                co_return;
            }
            proto.sse = sse->info;
            proto.access_key = std::string(c.access_key.as_string_view());
            // the checksum of the parts and of the whole: COMPOSITE (a checksum
            // of the parts' checksums) by default, FULL_OBJECT for the CRCs
            // when asked (CRC64NVME: only that)
            std::string_view asked = r.header("x-amz-checksum-algorithm").as_string_view();
            if (!asked.empty()) {
                checksum alg = checksum_named(sigv4::detail::header_value(asked));
                if (alg == checksum::none) {
                    answer_error(w, c, s3_error("InvalidRequest", "Checksum algorithm provided is unsupported.", 400));
                    co_return;
                }
                std::string type = sigv4::detail::header_value(r.header("x-amz-checksum-type").as_string_view());
                if (type.empty()) {
                    type = alg == checksum::crc64nvme ? "FULL_OBJECT" : "COMPOSITE";
                }
                const bool crc = alg == checksum::crc32 || alg == checksum::crc32c || alg == checksum::crc64nvme;
                if ((type != "COMPOSITE" && type != "FULL_OBJECT") || (type == "FULL_OBJECT" && !crc) || (type == "COMPOSITE" && alg == checksum::crc64nvme)) {
                    answer_error(w, c, s3_error("InvalidRequest", "The " + std::string(to_string(alg).as_string_view()) + " checksum algorithm does not support the " + type + " checksum type.", 400));
                    co_return;
                }
                proto.checksum_alg = std::string(to_string(alg).as_string_view());
                proto.checksum_type = type;
            }
            // rules-lint: ok an upload's record, short
            UploadPlain u;
            u.id = random_hex(16);
            u.key = plain(c.key);
            u.initiated_ms = now_ms();
            u.proto = proto;
            bool exists = false;
            bool full = false;
            {
                async::detail::SweepLock g(s->store->lock, StoreLockName);
                if (BucketPlain* b = bucket_of(*s->store, c.bucket)) {
                    exists = true;
                    // the bucket's cap, then the key's share (DESIGN 1248)
                    full = (s->max_uploads && b->uploads.size() >= s->max_uploads) ||
                           (s->max_uploads_per_key && upload_count(*b, u.proto.access_key) >= s->max_uploads_per_key);
                    if (!full) {
                        upload_enter(*b, u).saving = 1;   // until upload.json is written
                    }
                }
            }
            if (!exists) {
                answer_error(w, c, no_such_bucket().make());
                co_return;
            }
            if (full) {
                answer_error(w, c, slow_down());
                co_return;
            }
            auto saved = co_await save_upload(s->store, plain(c.bucket), u);
            {
                async::detail::SweepLock g(s->store->lock, StoreLockName);
                if (BucketPlain* b = bucket_of(*s->store, c.bucket)) {
                    if (auto it = b->uploads.find(u.id); it != b->uploads.end()) {
                        if (!saved) {
                            upload_leave(*b, it);
                        } else {
                            --it->second.saving;
                        }
                    }
                }
            }
            if (!saved) {
                answer_error(w, c, s3_error("InternalError", "the storage refused the upload", 500));
                co_return;
            }
            XmlOut x;
            x.open("InitiateMultipartUploadResult", true);
            x.leaf("Bucket", c.bucket);
            x.leaf("Key", c.key);
            x.leaf("UploadId", u.id);
            x.close("InitiateMultipartUploadResult");
            if (sse->info.kind == 1) {
                w.set_header("x-amz-server-side-encryption", "AES256");
            }
            if (!proto.checksum_alg.empty()) {
                w.set_header("x-amz-checksum-algorithm", string(proto.checksum_alg));
                w.set_header("x-amz-checksum-type", string(proto.checksum_type));
            }
            answer_xml(w, x.s);
        }

        async::task<> upload_part(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept {
            // rules-lint: ok short: an upload id
            std::string id = qv(c, "uploadId");
            // rules-lint: ok short: a part number
            std::string pn = qv(c, "partNumber");
            int number = pn.empty() || pn.size() > 5 ? 0 : std::atoi(pn.c_str());
            if (number < 1 || number > 10000) {
                answer_error(w, c, s3_error("InvalidArgument", "Part number must be an integer between 1 and 10000, inclusive", 400));
                co_return;
            }
            Refusal no;
            // the upload's record read in a scope that ends before the first
            // suspension: the frame keeps its data key and its algorithm
            // alone, never the record of its parts across the body's read
            // (DESIGN 1429)
            optional<crypto::secret<32>> material;
            checksum upload_alg = checksum::none;
            {
                UploadPlain u;
                {
                    async::detail::SweepLock g(s->store->lock, StoreLockName);
                    BucketPlain* b = bucket_of(*s->store, c.bucket);
                    auto it = b ? b->uploads.find(id) : decltype(b->uploads)::iterator();
                    if (!b || it == b->uploads.end() || it->second.key != std::string_view(c.key)) {
                        no = no_such_upload();
                    } else if (it->second.completing) {
                        no = upload_busy_refusal();
                    } else {
                        u = it->second;
                    }
                }
                if (no) {
                    answer_error(w, c, no.make());
                    co_return;
                }
                auto key = upload_key(*s, r, c.bucket, u);
                if (!key) {
                    answer_error(w, c, key.error());
                    co_return;
                }
                material = std::move(*key);   // the secret's own move: the source zeroed (RULES 3.17)
                upload_alg = checksum_named(u.proto.checksum_alg);
            }
            // rules-lint: ok short: a directory
            std::string dir = s->store->memory ? std::string() : plain(c.bucket) + "/uploads/" + id;
            // rules-lint: ok a part's record, short
            PartPlain part;
            part.number = number;
            const bool copy = !r.header("x-amz-copy-source").empty();
            if (copy) {
                // rules-lint: ok short: a source bucket's name and key
                std::string src_bucket, src_key;
                auto src = copy_source_version(*s, c, r, src_bucket, src_key);
                if (!src) {
                    answer_error(w, c, src.error());
                    co_return;
                }
                auto sk = read_key(*s, r, src_bucket, *src, true);
                if (!sk) {
                    answer_error(w, c, sk.error());
                    co_return;
                }
                uint64_t first = 0, last1 = src->size;
                std::string_view range = r.header("x-amz-copy-source-range").as_string_view();
                if (!range.empty()) {
                    auto rr = range_of(range, src->size);
                    if (!rr || !*rr) {
                        answer_error(w, c, s3_error("InvalidArgument", "The x-amz-copy-source-range value must be of the form bytes=first-last where first and last are the zero-based offsets of the first and last bytes to copy", 400));
                        co_return;
                    }
                    first = (*rr)->first;
                    last1 = (*rr)->second + 1;
                }
                auto bw = co_await blob_begin(s->store, dir, std::move(material));
                if (!bw) {
                    answer_error(w, c, s3_error("InternalError", "the storage refused the write", 500));
                    co_return;
                }
                io::reader in = object_reader(s->store, *src, std::move(*sk), first, last1);
                crypto::md5 md5;
                Checksummer sum(upload_alg == checksum::none ? checksum::crc64nvme : upload_alg);
                vector<byte> buf;   // managed: the reads are given a slice with its owner, which the write keeps (DESIGN 825)
                sgcl::detail::VectorOverwrite::resize(buf, 256 * 1024);   // only the bytes a read wrote are used
                for (;;) {
                    auto n = co_await in.async_read(buf.as_slice());
                    if (!n) {
                        blob_abandon(**bw);
                        answer_error(w, c, s3_error("InternalError", "the source could not be read", 500));
                        co_return;
                    }
                    if (*n == 0) {
                        break;
                    }
                    const slice<const byte> got = buf.as_slice(0, *n);
                    md5.update(got);
                    sum.update(got);
                    if (!co_await blob_write(*bw, got)) {
                        blob_abandon(**bw);
                        answer_error(w, c, s3_error("InternalError", "the storage refused the write", 500));
                        co_return;
                    }
                }
                auto seg = co_await blob_finish(*bw);
                if (!seg) {
                    answer_error(w, c, s3_error("InternalError", "the storage refused the write", 500));
                    co_return;
                }
                part.segment = *seg;
                part.size = seg->size;
                // rules-lint: ok K6: a part's ETag, public
                part.etag = sigv4::detail::hex(md5.value());
                part.checksum_alg = std::string(to_string(sum.kind).as_string_view());
                part.checksum = sum.base64();
            } else {
                auto got = co_await receive(s, c, r, dir, std::move(material), s->max_part, upload_alg == checksum::none ? checksum::crc64nvme : upload_alg);
                if (!got) {
                    answer_error(w, c, got.error());
                    co_return;
                }
                if (upload_alg != checksum::none && got->alg != upload_alg) {
                    drop_blob(*s->store, got->segment);
                    answer_error(w, c, s3_error("InvalidRequest", "Checksum Type mismatch occurred, expected checksum Type: " + std::string(to_string(upload_alg).as_string_view()), 400));
                    co_return;
                }
                part.segment = got->segment;
                part.size = got->size;
                part.etag = sigv4::detail::hex(got->md5.data(), 16);
                if (got->alg != checksum::none) {
                    part.checksum_alg = std::string(to_string(got->alg).as_string_view());
                    part.checksum = got->checksum_base64;
                }
            }
            part.mtime_ms = now_ms();
            // rules-lint: ok short: one segment
            optional<Segment> replaced;
            // rules-lint: ok the upload's record (at most 10000 parts, each a store's segment and the part's sums), across save_upload's
            // write of upload.json alone (the file system's wait on the blocking pool, which no peer holds): the part's body is read before
            UploadPlain copy_of;
            Removals later;
            {
                async::detail::SweepLock g(s->store->lock, StoreLockName);
                BucketPlain* b = bucket_of(*s->store, c.bucket);
                auto it = b ? b->uploads.find(id) : decltype(b->uploads)::iterator();
                if (!b || it == b->uploads.end()) {
                    blob_remove(*s->store, part.segment, later);
                    no = no_such_upload(false);
                } else if (it->second.completing) {
                    // a complete took the parts as they were: this one is not among them
                    blob_remove(*s->store, part.segment, later);
                    no = upload_busy_refusal();
                } else {
                    if (auto old = it->second.parts.find(number); old != it->second.parts.end()) {
                        replaced = old->second.segment;
                    }
                    it->second.parts[number] = part;
                    ++it->second.saving;   // until upload.json is written: a complete or an abort would race the write
                    copy_of = it->second;
                }
            }
            if (no) {
                later.run();
                answer_error(w, c, no.make());
                co_return;
            }
            (void)co_await save_upload(s->store, plain(c.bucket), copy_of);
            {
                async::detail::SweepLock g(s->store->lock, StoreLockName);
                if (BucketPlain* b = bucket_of(*s->store, c.bucket)) {
                    if (auto it = b->uploads.find(id); it != b->uploads.end()) {
                        --it->second.saving;
                    }
                }
                if (replaced) {
                    blob_remove(*s->store, *replaced, later);
                }
            }
            later.run();
            if (copy) {
                XmlOut x;
                x.open("CopyPartResult", true);
                x.leaf("LastModified", iso_time(time::datetime::from_unix_milli(part.mtime_ms, time::zone::utc())));
                x.leaf("ETag", etag_quoted(part.etag));
                if (!part.checksum.empty()) {
                    x.leaf(("Checksum" + part.checksum_alg).c_str(), part.checksum);
                }
                x.close("CopyPartResult");
                answer_xml(w, x.s);
                co_return;
            }
            w.set_header("ETag", string(etag_quoted(part.etag)));
            if (!part.checksum.empty()) {
                w.set_header(string(checksum_field(checksum_named(part.checksum_alg))), string(part.checksum));
            }
            w.set_status(200);
        }

        uint64_t crc_combine(checksum alg, uint64_t a, uint64_t b, uint64_t b_length) noexcept {
            switch (alg) {
                case checksum::crc32: return hash::crc32::combine(uint32_t(a), uint32_t(b), b_length);
                case checksum::crc32c: return hash::crc32c::combine(uint32_t(a), uint32_t(b), b_length);
                default: return hash::detail::crc_combine<uint64_t, 0x9A6C9329AC4BC9B5ull>(a, b, b_length);   // CRC-64/NVME's polynomial reflected
            }
        }

        async::task<> complete_upload(tracked_ptr<ServerState> s, Ctx c, net::http::request r, net::http::response_writer w) noexcept {
            const std::string_view id = qview(c, "uploadId");   // a view into the query this frame's Ctx keeps
            auto body = co_await io::async_read_all(io::limit_reader(r.body(), 4 << 20));
            if (!body) {
                answer_error(w, c, s3_error("IncompleteBody", "the body could not be read", 400));
                co_return;
            }
            auto doc = encoding::xml::parse(string(std::string_view(reinterpret_cast<const char*>(body->data()), body->size())), {.keep_whitespace = true});
            if (!doc || doc->local_name().as_string_view() != "CompleteMultipartUpload") {
                answer_error(w, c, s3_error("MalformedXML", "The XML you provided was not well-formed or did not validate against our published schema.", 400));
                co_return;
            }
            // The claim, the version moved into commit and the parts left
            // out stay in the frame across commit; the upload's record, the
            // parts' sums and the ETags' bytes are made in a scope that ends
            // before it (DESIGN 1429)
            CompletingClaim claim{*s, c, false};
            // rules-lint: ok empty until the scope below fills it, which awaits nothing, then moved into commit at its await, the one
            // suspension it lives across
            Version v;
            vector<Segment> unused;   // the parts left out of the object: removed with the upload
            {
                UploadPlain u;
                Refusal no;
                {
                    async::detail::SweepLock g(s->store->lock, StoreLockName);
                    BucketPlain* b = bucket_of(*s->store, c.bucket);
                    auto it = b ? b->uploads.find(id) : decltype(b->uploads)::iterator();
                    if (!b || it == b->uploads.end() || it->second.key != std::string_view(c.key)) {
                        no = no_such_upload();
                    } else if (it->second.completing || it->second.saving > 0) {
                        no = upload_busy_refusal();
                    } else {
                        // claimed (net-mail-cloud 8): a second complete, an abort or a
                        // part's upload of it refused until this one ends
                        it->second.completing = true;
                        u = it->second;
                    }
                }
                if (no) {
                    answer_error(w, c, no.make());
                    co_return;
                }
                claim.held = true;
                // the parts named, ascending, each the one uploaded with its ETag
                v = u.proto;
                v.key = plain(c.key);
                v.segments.clear();
                std::string md5s;
                checksum alg = checksum_named(u.proto.checksum_alg);
                bool full_object = u.proto.checksum_type == "FULL_OBJECT";
                // an upload of no algorithm: the whole object's CRC64NVME from its
                // parts' (each gets one by default), when every part has one
                const bool defaulted = alg == checksum::none;
                if (defaulted) {
                    alg = checksum::crc64nvme;
                    full_object = true;
                }
                bool lost = false;
                v.part_checksums.clear();
                std::string part_sums;     // COMPOSITE: the parts' raw checksums, one after another
                uint64_t whole_crc = 0;    // FULL_OBJECT: the CRCs combined
                int previous = 0;
                size_t n = 0;
                for (auto p : doc->children("Part")) {
                    int number = int(number_of(p, "PartNumber"));
                    std::string etag = unquoted(text_of(p, "ETag"));
                    if (number <= previous) {
                        answer_error(w, c, s3_error("InvalidPartOrder", "The list of parts was not in ascending order. The parts list must be specified in order by part number.", 400));
                        co_return;
                    }
                    previous = number;
                    auto it = u.parts.find(number);
                    if (it == u.parts.end() || it->second.etag != etag) {
                        answer_error(w, c, s3_error("InvalidPart", "One or more of the specified parts could not be found. The part might not have been uploaded, or the specified entity tag might not have matched the part's entity tag.", 400));
                        co_return;
                    }
                    // the part's checksum: the one given here must be the one kept
                    // (InvalidPart); an upload of an algorithm needs every part's
                    for (checksum k : {checksum::crc32, checksum::crc32c, checksum::crc64nvme, checksum::sha1, checksum::sha256}) {
                        std::string given = text_of(p, ("Checksum" + std::string(to_string(k).as_string_view())).c_str());
                        if (!given.empty() && (k != checksum_named(it->second.checksum_alg) || given != it->second.checksum)) {
                            answer_error(w, c, s3_error("InvalidPart", "One or more of the specified parts could not be found. The part might not have been uploaded, or the specified entity tag might not have matched the part's entity tag.", 400));
                            co_return;
                        }
                    }
                    v.part_checksums.push_back(it->second.checksum);
                    if (!lost) {
                        std::string raw = checksum_raw(alg, it->second.checksum);
                        if (checksum_named(it->second.checksum_alg) != alg || raw.empty()) {
                            if (!defaulted) {
                                answer_error(w, c, s3_error("InvalidRequest", "The upload was created using a " + u.proto.checksum_alg + " checksum. The complete request must include the checksum for each part. It was missing for part " + std::to_string(number) + " in the request.", 400));
                                co_return;
                            }
                            lost = true;
                        }
                    }
                    if (!lost) {
                        std::string raw = checksum_raw(alg, it->second.checksum);
                        if (full_object) {
                            uint64_t crc = 0;
                            for (char ch : raw) {
                                crc = crc << 8 | uint8_t(ch);
                            }
                            whole_crc = n == 0 ? crc : crc_combine(alg, whole_crc, crc, it->second.size);
                        } else {
                            part_sums += raw;
                        }
                    }
                    ++n;
                    v.segments.push_back(it->second.segment);
                    v.size += it->second.size;
                    for (size_t i = 0; i + 1 < it->second.etag.size(); i += 2) {
                        md5s += char(sigv4::detail::hex_value(it->second.etag[i]) * 16 + sigv4::detail::hex_value(it->second.etag[i + 1]));
                    }
                }
                if (n == 0) {
                    answer_error(w, c, s3_error("MalformedXML", "The XML you provided was not well-formed or did not validate against our published schema.", 400));
                    co_return;
                }
                for (size_t i = 0; i + 1 < v.segments.size(); ++i) {
                    if (v.segments[i].size < (uint64_t(5) << 20)) {
                        answer_error(w, c, s3_error("EntityTooSmall", "Your proposed upload is smaller than the minimum allowed object size.", 400));
                        co_return;
                    }
                }
                v.etag = sigv4::detail::hex(crypto::md5::of(span<const byte>(reinterpret_cast<const byte*>(md5s.data()), md5s.size()))) + "-" + std::to_string(n);
                v.mtime_ms = now_ms();
                v.access_key = std::string(c.access_key.as_string_view());
                if (lost) {
                    v.checksum_alg.clear();
                    v.checksum.clear();
                    v.checksum_type.clear();
                } else {
                    v.checksum_alg = std::string(to_string(alg).as_string_view());
                    v.checksum_type = full_object ? "FULL_OBJECT" : "COMPOSITE";
                    if (full_object) {
                        std::string raw;
                        const int bytes = alg == checksum::crc64nvme ? 8 : 4;
                        for (int i = bytes - 1; i >= 0; --i) {
                            raw += char(whole_crc >> (8 * i));
                        }
                        v.checksum = base64_of(raw);
                    } else {
                        Checksummer of_parts(alg);
                        of_parts.update(span<const byte>(reinterpret_cast<const byte*>(part_sums.data()), part_sums.size()));
                        v.checksum = of_parts.base64() + "-" + std::to_string(n);
                    }
                    // the whole object's checksum, when the request gives it, must agree
                    std::string given(r.header(string(checksum_field(alg))).as_string_view());
                    if (!given.empty() && given != v.checksum) {
                        answer_error(w, c, bad_checksum(alg));
                        co_return;
                    }
                }
                if (v.size > s->max_object) {
                    answer_error(w, c, s3_error("EntityTooLarge", "Your proposed upload exceeds the maximum allowed object size.", 400));
                    co_return;
                }
                // the parts left out of the object: removed with the upload
                for (auto& [num, p] : u.parts) {
                    bool used = false;
                    for (auto& g : v.segments) {
                        used |= g.blob == p.segment.blob;
                    }
                    if (!used) {
                        unused.push_back(p.segment);
                    }
                }
            }
            // a part's blob moves under the key on disk: the version refers to it where it lies
            // a refusal of the storage keeps the parts' blobs: the claim gives
            // the upload back whole, for the client's retry
            auto done = co_await commit(s, plain(c.bucket), std::move(v), std::string(r.header("If-None-Match").as_string_view()), std::string(r.header("If-Match").as_string_view()), nullopt, true);
            if (!done) {
                answer_error(w, c, done.error());
                co_return;
            }
            {
                claim.held = false;
                Removals later;
                {
                    async::detail::SweepLock g(s->store->lock, StoreLockName);
                    if (BucketPlain* b = bucket_of(*s->store, c.bucket)) {
                        if (auto it = b->uploads.find(id); it != b->uploads.end()) {
                            upload_leave(*b, it);
                        }
                    }
                    for (auto& g2 : unused) {
                        blob_remove(*s->store, g2, later);
                    }
                    if (!s->store->memory) {
                        later.files.push_back(s->store->root + "/" + plain(c.bucket) + "/uploads/" + plain(id) + "/upload.json");
                    }
                }
                later.run();
            }
            if (done->id != "null") {
                w.set_header("x-amz-version-id", string(done->id));
            }
            XmlOut x;
            x.open("CompleteMultipartUploadResult", true);
            x.leaf("Location", "/" + plain(c.bucket) + "/" + plain(c.key));
            x.leaf("Bucket", c.bucket);
            x.leaf("Key", c.key);
            x.leaf("ETag", etag_quoted(done->etag));
            if (!done->checksum.empty()) {
                x.leaf(("Checksum" + done->checksum_alg).c_str(), done->checksum);
                x.leaf("ChecksumType", done->checksum_type);
            }
            x.close("CompleteMultipartUploadResult");
            answer_xml(w, x.s);
        }

        async::task<> abort_upload(tracked_ptr<ServerState> s, Ctx c, net::http::response_writer w) noexcept {
            std::string id = qv(c, "uploadId");
            Refusal no;
            Removals later;
            {
                async::detail::SweepLock g(s->store->lock, StoreLockName);
                BucketPlain* b = bucket_of(*s->store, c.bucket);
                auto it = b ? b->uploads.find(id) : decltype(b->uploads)::iterator();
                if (!b || it == b->uploads.end() || it->second.key != std::string_view(c.key)) {
                    no = no_such_upload();
                } else if (it->second.completing || it->second.saving > 0) {
                    // its parts becoming an object's, or its upload.json being
                    // written (a late write would bring the upload back)
                    no = upload_busy_refusal();
                } else {
                    for (auto& [n, p] : it->second.parts) {
                        blob_remove(*s->store, p.segment, later);
                    }
                    upload_leave(*b, it);
                    remove_upload_files(*s->store, c.bucket, id, later);
                }
            }
            if (no) {
                answer_error(w, c, no.make());
                co_return;
            }
            later.run();
            w.set_status(204);
        }

        void list_parts(ServerState& s, const Ctx& c, net::http::response_writer& w) {
            std::string id = qv(c, "uploadId");
            int marker = std::atoi(qv(c, "part-number-marker").c_str());
            // the parts' text made under the lock in plain memory, the answer after it (StoreLockName)
            async::detail::SweepLock g(s.store->lock, StoreLockName);
            BucketPlain* b = bucket_of(*s.store, c.bucket);
            auto it = b ? b->uploads.find(id) : decltype(b->uploads)::iterator();
            if (!b || it == b->uploads.end() || it->second.key != std::string_view(c.key)) {
                g.unlock();
                answer_error(w, c, no_such_upload(false).make());
                return;
            }
            const size_t max = 1000;
            XmlOut x;
            x.open("ListPartsResult", true);
            x.leaf("Bucket", c.bucket);
            x.leaf("Key", c.key);
            x.leaf("UploadId", id);
            x.leaf("PartNumberMarker", std::to_string(marker));
            x.leaf("MaxParts", std::to_string(max));
            std::string body;
            size_t count = 0;
            int last = 0;
            bool truncated = false;
            for (auto& [n, p] : it->second.parts) {
                if (n <= marker) {
                    continue;
                }
                if (count == max) {
                    truncated = true;
                    break;
                }
                XmlOut o;
                o.s.clear();
                o.open("Part");
                o.leaf("PartNumber", std::to_string(n));
                o.leaf("LastModified", iso_time(time::datetime::from_unix_milli(p.mtime_ms, time::zone::utc())));
                o.leaf("ETag", etag_quoted(p.etag));
                o.leaf("Size", std::to_string(p.size));
                if (!p.checksum.empty()) {
                    o.leaf("Checksum" + p.checksum_alg, p.checksum);
                }
                o.close("Part");
                body += o.s;
                ++count;
                last = n;
            }
            g.unlock();
            x.leaf("IsTruncated", truncated ? "true" : "false");
            if (truncated) {
                x.leaf("NextPartNumberMarker", std::to_string(last));
            }
            x.s += body;
            x.close("ListPartsResult");
            answer_xml(w, x.s);
        }

        async::task<> apply_lifecycle(tracked_ptr<ServerState> s) noexcept {
            struct Todo {
                std::string bucket;
                std::string key;
                std::string id;
                bool marker = false;      // a delete marker to make (expiry of a versioned current version)
            };
            // rules-lint: ok the lifecycle's own work list; no peer; the store's writes
            std::vector<Todo> todo;
            // rules-lint: ok the lifecycle's own work list; the store's writes
            std::vector<pair<std::string, std::string>> aborts;
            const int64_t now = now_ms();
            {
                async::detail::SweepLock g(s->store->lock, StoreLockName);
                for (auto& [bn, b] : s->store->buckets) {
                    for (auto& rule : b.rules) {
                        for (auto it = b.keys.lower_bound(rule.prefix); it != b.keys.end() && it->first.compare(0, rule.prefix.size(), rule.prefix) == 0; ++it) {
                            auto& vs = it->second;
                            if (vs.empty()) {
                                continue;
                            }
                            if (rule.expire >= 0 && !vs.front().delete_marker && now - vs.front().mtime_ms >= int64_t(rule.expire) * 86400000) {
                                todo.push_back(Todo{bn, it->first, vs.front().id, b.versioning == 1});
                            }
                            if (rule.noncurrent >= 0) {
                                for (size_t i = 1; i < vs.size(); ++i) {
                                    // noncurrent since its successor came
                                    if (now - vs[i - 1].mtime_ms >= int64_t(rule.noncurrent) * 86400000) {
                                        todo.push_back(Todo{bn, it->first, vs[i].id, false});
                                    }
                                }
                            }
                            // a delete marker alone, every version gone: removed too
                            if (rule.expire >= 0 && vs.size() == 1 && vs.front().delete_marker) {
                                todo.push_back(Todo{bn, it->first, vs.front().id, false});
                            }
                        }
                        if (rule.abort >= 0) {
                            for (auto& [id, u] : b.uploads) {
                                if (u.key.compare(0, rule.prefix.size(), rule.prefix) == 0 && now - u.initiated_ms >= int64_t(rule.abort) * 86400000) {
                                    aborts.push_back({bn, id});
                                }
                            }
                        }
                    }
                }
            }
            for (auto& t : todo) {
                if (s->closed.load()) {
                    co_return;
                }
                if (t.marker) {
                    // rules-lint: ok a delete marker, short
                    Version m;
                    m.key = t.key;
                    m.delete_marker = true;
                    m.mtime_ms = now_ms();
                    (void)co_await commit(s, t.bucket, std::move(m), std::string(), std::string(), event::kind::expired);
                } else {
                    (void)co_await drop_version(s, t.bucket, t.key, t.id, event::kind::expired, "");
                }
            }
            Removals later;
            {
                async::detail::SweepLock g(s->store->lock, StoreLockName);
                for (auto& [bn, id] : aborts) {
                    BucketPlain* b = bucket_of(*s->store, bn);
                    if (!b) {
                        continue;
                    }
                    auto it = b->uploads.find(id);
                    if (it == b->uploads.end() || it->second.completing || it->second.saving > 0) {
                        continue;   // gone, being completed, or being written: the next pass
                    }
                    for (auto& [n, p] : it->second.parts) {
                        blob_remove(*s->store, p.segment, later);
                    }
                    upload_leave(*b, it);
                    remove_upload_files(*s->store, bn, id, later);
                }
            }
            later.run();
        }

        async::task<> lifecycle_loop(weak_ptr<ServerState> weak, duration interval, async::stop_token stop) noexcept {
            LifecycleTicks t{async::tick(interval)};
            for (;;) {
                size_t served = co_await async::select(t.ticks.on_receive([] {}), stop.on_stop([] {}));
                if (served != 0 || stop.stop_requested()) {
                    co_return;
                }
                auto s = weak.lock();
                if (!s || s->closed.load()) {
                    co_return;
                }
                co_await apply_lifecycle(s);
            }
        }

        async::task<> event_loop(async::channel<event> ch, function<async::task<>(const event&)> f, function<void(const string&)> on_error) noexcept {
            for (;;) {
                auto e = co_await ch.receive();
                if (!e) {
                    co_return;
                }
                try {
                    co_await f(*e);
                } catch (...) {
                    // the program's handler's failure told to on_error; the
                    // next event goes on (DESIGN 1244)
                    net::detail::tell_error(on_error, "s3", net::detail::thrown_text("on_event", std::current_exception()));
                }
            }
        }

        Query query_of(std::string_view q) {
            Query out;
            size_t at = 0;
            while (at < q.size()) {
                size_t amp = q.find('&', at);
                std::string_view item = q.substr(at, amp == std::string_view::npos ? std::string_view::npos : amp - at);
                at = amp == std::string_view::npos ? q.size() : amp + 1;
                if (item.empty()) {
                    continue;
                }
                size_t eq = item.find('=');
                std::string name = sigv4::detail::percent_decoded(item.substr(0, eq));
                std::string value = eq == std::string_view::npos ? std::string() : sigv4::detail::percent_decoded(item.substr(eq + 1));
                // a "+" stays a "+" (a space comes as %20), as the signature's
                // canonical query reads it: the parameter acted on is the one
                // signed (net-mail-cloud 21)
                out.emplace(sgcl::detail::CountedString(std::string_view(name)), sgcl::detail::CountedString(std::string_view(value)));
            }
            return out;
        }

        bool cors(const ServerState& s, const net::http::request& r, net::http::response_writer& w) {
            if (s.cors_origins.empty()) {
                return false;
            }
            std::string_view origin = r.header("Origin").as_string_view();
            if (origin.empty()) {
                return false;
            }
            bool ok = false;
            for (auto& o : s.cors_origins) {
                ok |= o.as_string_view() == "*" || o.as_string_view() == origin;
            }
            if (!ok) {
                return false;
            }
            w.set_header("Access-Control-Allow-Origin", string(origin));
            w.set_header("Vary", "Origin");
            w.set_header("Access-Control-Expose-Headers", "ETag, x-amz-version-id, x-amz-request-id, x-amz-delete-marker");
            if (r.method().as_string_view() == "OPTIONS") {
                w.set_header("Access-Control-Allow-Methods", "GET, PUT, POST, DELETE, HEAD");
                string asked = r.header("Access-Control-Request-Headers");
                w.set_header("Access-Control-Allow-Headers", asked.empty() ? string("*") : asked);
                w.set_header("Access-Control-Max-Age", "3600");
                w.set_status(200);
                return true;
            }
            return false;
        }

        async::task<> serve(tracked_ptr<ServerState> s, net::http::request r, net::http::response_writer w) noexcept {
            Ctx c;
            c.request_id = string(random_hex(8));
            c.method = r.method().as_string_view();
            c.head = c.method == "HEAD";
            w.set_header("x-amz-request-id", c.request_id);
            w.set_header("Server", "sgcl-s3");
            if (cors(*s, r, w)) {
                co_return;
            }
            // the bucket and the key: from the Host under the domain, or the
            // path; the target's texts made in a scope that ends before the
            // first suspension, the Ctx (counted) keeping what is read of
            // them (DESIGN 1429)
            {
                auto& impl = *net::http::detail::RequestAccess::impl(r);
                std::string target = !impl.target.empty() ? std::string(impl.target.as_string_view()) : std::string(r.url().request_target().as_string_view());
                size_t q = target.find('?');
                std::string path = sigv4::detail::percent_decoded(std::string_view(target).substr(0, q));
                c.query = query_of(q == std::string::npos ? std::string_view() : std::string_view(target).substr(q + 1));
                std::string host(r.header("Host").as_string_view());
                if (size_t colon = host.rfind(':'); colon != std::string::npos && host.find(']') == std::string::npos) {
                    // rules-lint: ok no secret: host is the request's Host field; the key's secret goes to sigv4::detail::verify as a secret_text
                    host.resize(colon);
                }
                host = sigv4::detail::lowered(host);
                const std::string_view domain = s->domain.as_string_view();   // the program's configured domain
                std::string_view rest = path;
                if (!rest.empty() && rest.front() == '/') {
                    rest.remove_prefix(1);
                }
                if (!domain.empty() && host.size() > domain.size() + 1 && std::string_view(host).substr(host.size() - domain.size()) == domain && host[host.size() - domain.size() - 1] == '.') {
                    c.bucket = std::string_view(host).substr(0, host.size() - domain.size() - 1);
                    c.key = rest;
                } else {
                    size_t slash = rest.find('/');
                    c.bucket = rest.substr(0, slash);
                    c.key = slash == std::string_view::npos ? std::string_view() : rest.substr(slash + 1);
                }
            }
            // who signed it
            bool signed_request = !r.header("Authorization").empty() || c.query.count("X-Amz-Signature");
            if (signed_request) {
                sigv4::options so;
                so.region = s->region;
                so.service = string("s3");
                // the key's secret, cloned under the lock (close() zeroes the
                // keys under it): a secret_text of the request, gone with it.
                // A closed server knows no key, and a key whose secret is
                // empty is no key: an empty secret is a valid HMAC key, so a
                // request signed with "" would pass (module review C1)
                auto lookup = [s](const string& ak) -> optional<crypto::secret_text> {
                    std::lock_guard<std::mutex> g(s->keys_lock);
                    if (s->closed.load()) {
                        return nullopt;
                    }
                    const s3::key* k = key_of(*s, ak.as_string_view());
                    if (!k || k->secret_key.empty()) {
                        return nullopt;
                    }
                    return k->secret_key.clone();
                };
                auto v = sigv4::verify(r, function<optional<crypto::secret_text>(const string&)>(lookup), so, s->clock_skew);
                if (!v) {
                    answer_error(w, c, auth_error(v.error()));
                    co_return;
                }
                c.access_key = v->access_key;
                if (auto secret = lookup(c.access_key)) {
                    c.secret = std::move(*secret);
                }
                c.auth = std::move(*v);
            } else if (!s->allow_anonymous) {
                answer_error(w, c, s3_error("AccessDenied", "Access Denied", 403));
                co_return;
            }
            // what it asks
            const std::string_view m = c.method;
            auto deny = [&] { answer_error(w, c, s3_error("AccessDenied", "Access Denied", 403)); };
            auto unsupported = [&] { answer_error(w, c, s3_error("NotImplemented", "A header or a parameter you provided implies functionality that is not implemented", 501)); };
            static constexpr const char* NotServed[] = {"acl", "policy", "cors", "tagging", "website", "encryption", "replication", "logging", "notification", "object-lock", "retention", "legal-hold", "requestPayment", "accelerate", "analytics", "inventory", "metrics", "ownershipControls", "publicAccessBlock", "intelligent-tiering", "select", "restore", "torrent", "attributes"};
            for (auto n : NotServed) {
                if (has(c, n)) {
                    unsupported();
                    co_return;
                }
            }
            if (c.bucket.empty()) {
                if (m != "GET") {
                    answer_error(w, c, s3_error("MethodNotAllowed", "The specified method is not allowed against this resource.", 405));
                    co_return;
                }
                if (c.access_key.empty() && !s->allow_anonymous) {
                    deny();
                    co_return;
                }
                list_buckets(*s, c, r, w);
                co_return;
            }
            if (c.key.empty()) {
                // ---- the bucket
                if (has(c, "versioning") || has(c, "lifecycle")) {
                    if (!allowed(*s, c, operation::configure_bucket, c.bucket, "", "", r)) {
                        deny();
                        co_return;
                    }
                    bool exists = false;
                    {
                        async::detail::SweepLock g(s->store->lock, StoreLockName);
                        exists = bucket_of(*s->store, c.bucket) != nullptr;
                    }
                    if (!exists) {
                        answer_error(w, c, no_such_bucket().make());
                        co_return;
                    }
                    if (has(c, "versioning")) {
                        if (m == "GET") {
                            int v = 0;
                            {
                                async::detail::SweepLock g(s->store->lock, StoreLockName);
                                BucketPlain* b = bucket_of(*s->store, c.bucket);
                                exists = b != nullptr;   // removed since the look above: answered as gone
                                if (b) {
                                    v = b->versioning;
                                }
                            }
                            if (!exists) {
                                answer_error(w, c, no_such_bucket().make());
                                co_return;
                            }
                            XmlOut x;
                            x.open("VersioningConfiguration", true);
                            if (v) {
                                x.leaf("Status", v == 1 ? "Enabled" : "Suspended");
                            }
                            x.close("VersioningConfiguration");
                            answer_xml(w, x.s);
                            co_return;
                        }
                        if (m != "PUT") {
                            answer_error(w, c, s3_error("MethodNotAllowed", "The specified method is not allowed against this resource.", 405));
                            co_return;
                        }
                        auto body = co_await io::async_read_all(io::limit_reader(r.body(), 64 * 1024));
                        auto doc = body ? encoding::xml::parse(string(std::string_view(reinterpret_cast<const char*>(body->data()), body->size())), {.keep_whitespace = true}) : expected<encoding::xml, encoding::error>(encoding::xml());
                        // rules-lint: ok a versioning status, Enabled or Suspended: any other ends the request before its next suspension
                        std::string status = body && doc ? text_of(*doc, "Status") : std::string();
                        if (!body || !doc || (status != "Enabled" && status != "Suspended")) {
                            answer_error(w, c, s3_error("MalformedXML", "The XML you provided was not well-formed or did not validate against our published schema.", 400));
                            co_return;
                        }
                        {
                            async::detail::SweepLock g(s->store->lock, StoreLockName);
                            if (BucketPlain* bb = bucket_of(*s->store, c.bucket)) {
                                bb->versioning = status == "Enabled" ? 1 : 2;
                            }
                        }
                        auto saved = co_await save_bucket_config(s, plain(c.bucket));
                        if (!saved) {
                            answer_error(w, c, saved.error());
                            co_return;
                        }
                        w.set_status(200);
                        co_return;
                    }
                    // lifecycle
                    if (m == "GET") {
                        std::vector<RulePlain> plain;   // copied under the lock, the rules made after it
                        {
                            async::detail::SweepLock g(s->store->lock, StoreLockName);
                            BucketPlain* b = bucket_of(*s->store, c.bucket);
                            exists = b != nullptr;   // removed since the look above: answered as gone
                            if (b) {
                                plain = b->rules;
                            }
                        }
                        if (!exists) {
                            answer_error(w, c, no_such_bucket().make());
                            co_return;
                        }
                        vector<lifecycle_rule> rules;
                        for (auto& rp : plain) {
                            lifecycle_rule lr;
                            lr.id = string(rp.id);
                            lr.prefix = string(rp.prefix);
                            if (rp.expire >= 0) {
                                lr.expire_days = rp.expire;
                            }
                            if (rp.noncurrent >= 0) {
                                lr.noncurrent_expire_days = rp.noncurrent;
                            }
                            if (rp.abort >= 0) {
                                lr.abort_multipart_days = rp.abort;
                            }
                            rules.push_back(lr);
                        }
                        if (rules.empty()) {
                            answer_error(w, c, s3_error("NoSuchLifecycleConfiguration", "The lifecycle configuration does not exist", 404));
                            co_return;
                        }
                        answer_xml(w, lifecycle_xml(rules));
                        co_return;
                    }
                    if (m == "DELETE" || m == "PUT") {
                        vector<lifecycle_rule> asked;   // managed: the parsed rules, none for a DELETE
                        if (m == "PUT") {
                            auto body = co_await io::async_read_all(io::limit_reader(r.body(), 1 << 20));
                            if (!body) {
                                answer_error(w, c, s3_error("IncompleteBody", "the body could not be read", 400));
                                co_return;
                            }
                            auto parsed = lifecycle_of(std::string_view(reinterpret_cast<const char*>(body->data()), body->size()));
                            if (!parsed) {
                                answer_error(w, c, parsed.error());
                                co_return;
                            }
                            asked = std::move(*parsed);
                        }
                        {
                            // the store's plain rules made and handed to the
                            // bucket in a scope that ends before the
                            // config's write (DESIGN 1429)
                            std::vector<RulePlain> rules;
                            for (auto& lr : asked) {
                                rules.push_back(RulePlain{std::string(lr.id.as_string_view()), std::string(lr.prefix.as_string_view()), lr.expire_days.value_or(-1), lr.noncurrent_expire_days.value_or(-1), lr.abort_multipart_days.value_or(-1)});
                            }
                            async::detail::SweepLock g(s->store->lock, StoreLockName);
                            if (BucketPlain* bb = bucket_of(*s->store, c.bucket)) {
                                bb->rules = std::move(rules);
                            }
                        }
                        auto saved = co_await save_bucket_config(s, plain(c.bucket));
                        if (!saved) {
                            answer_error(w, c, saved.error());
                            co_return;
                        }
                        w.set_status(m == "PUT" ? 200 : 204);
                        co_return;
                    }
                    answer_error(w, c, s3_error("MethodNotAllowed", "The specified method is not allowed against this resource.", 405));
                    co_return;
                }
                if (m == "PUT") {
                    if (!allowed(*s, c, operation::create_bucket, c.bucket, "", "", r)) {
                        deny();
                        co_return;
                    }
                    auto made = co_await make_bucket(s, plain(c.bucket), false);
                    if (!made) {
                        answer_error(w, c, made.error());
                        co_return;
                    }
                    w.set_header("Location", string::concat("/", c.bucket));
                    w.set_status(200);
                    co_return;
                }
                if (m == "DELETE") {
                    if (!allowed(*s, c, operation::remove_bucket, c.bucket, "", "", r)) {
                        deny();
                        co_return;
                    }
                    expected<void, error> removed;
                    {
                        // the bucket's stripe held across the removal: its
                        // directory goes after the store's lock, and a create
                        // of the same name waits for it (make_bucket)
                        auto guard = co_await key_lock(*s, c.bucket, "").scoped_lock();
                        removed = remove_bucket(*s, plain(c.bucket));
                    }
                    if (!removed) {
                        answer_error(w, c, removed.error());
                        co_return;
                    }
                    w.set_status(204);
                    co_return;
                }
                if (m == "HEAD") {
                    if (!allowed(*s, c, operation::head_bucket, c.bucket, "", "", r)) {
                        deny();
                        co_return;
                    }
                    bool exists = false;
                    {
                        async::detail::SweepLock g(s->store->lock, StoreLockName);
                        exists = bucket_of(*s->store, c.bucket) != nullptr;
                    }
                    if (!exists) {
                        answer_error(w, c, no_such_bucket().make());
                        co_return;
                    }
                    w.set_header("x-amz-bucket-region", s->region);
                    w.set_status(200);
                    co_return;
                }
                if (m == "POST" && has(c, "delete")) {
                    bool exists = false;
                    {
                        async::detail::SweepLock g(s->store->lock, StoreLockName);
                        exists = bucket_of(*s->store, c.bucket) != nullptr;
                    }
                    if (!exists) {
                        answer_error(w, c, no_such_bucket().make());
                        co_return;
                    }
                    co_await delete_objects(s, std::move(c), r, w);
                    co_return;
                }
                if (m != "GET") {
                    answer_error(w, c, s3_error("MethodNotAllowed", "The specified method is not allowed against this resource.", 405));
                    co_return;
                }
                if (!allowed(*s, c, has(c, "location") ? operation::head_bucket : operation::list_objects, c.bucket, "", "", r)) {
                    deny();
                    co_return;
                }
                // the query read before the lock (a continuation token
                // decoded), the keys walked under it into plain text, the
                // answer made after it (StoreLockName)
                const bool uploads = has(c, "uploads");
                const bool location = has(c, "location");
                ListQuery q;
                if (!uploads && !location) {
                    q = list_query(c, qv(c, "list-type") == "2", has(c, "versions"));
                }
                ListPage page;
                std::string text;
                bool exists = false;
                {
                    async::detail::SweepLock g(s->store->lock, StoreLockName);
                    if (BucketPlain* b = bucket_of(*s->store, c.bucket)) {
                        exists = true;
                        if (uploads) {
                            text = uploads_xml(*b, c);
                        } else if (!location) {
                            list_walk(*b, q, page);
                        }
                    }
                }
                if (!exists) {
                    answer_error(w, c, no_such_bucket().make());
                    co_return;
                }
                if (location) {
                    XmlOut x;
                    x.open("LocationConstraint", true);
                    x.s += s->region.as_string_view() == "us-east-1" ? std::string() : std::string(s->region.as_string_view());
                    x.close("LocationConstraint");
                    answer_xml(w, x.s);
                    co_return;
                }
                if (uploads) {
                    answer_xml(w, text);
                    co_return;
                }
                answer_xml(w, list_finish(c.bucket, c, q, page));
                co_return;
            }
            // ---- an object
            if (!valid_key(c.key)) {
                // AWS's KeyTooLongError past 1024 bytes; a segment "." or ".."
                // (a key of another object once a path is made of it) is this
                // server's refusal, InvalidArgument as DeleteObjects answers it
                answer_error(w, c, c.key.size() > 1024 ? s3_error("KeyTooLongError", "Your key is too long", 400)
                                                       : s3_error("InvalidArgument", "A key of 1 to 1024 bytes without a segment \".\" or \"..\"", 400));
                co_return;
            }
            const std::string_view version = qview(c, "versionId");   // a view into the query the Ctx keeps
            if (m == "GET" || m == "HEAD") {
                if (has(c, "uploadId")) {
                    if (!allowed(*s, c, operation::multipart, c.bucket, c.key, "", r)) {
                        deny();
                        co_return;
                    }
                    list_parts(*s, c, w);
                    co_return;
                }
                if (!allowed(*s, c, m == "GET" ? operation::get_object : operation::head_object, c.bucket, c.key, version, r)) {
                    deny();
                    co_return;
                }
                co_await get_object(s, std::move(c), r, w);
                co_return;
            }
            if (m == "PUT") {
                if (has(c, "uploadId")) {
                    if (!allowed(*s, c, operation::multipart, c.bucket, c.key, "", r)) {
                        deny();
                        co_return;
                    }
                    co_await upload_part(s, std::move(c), r, w);
                    co_return;
                }
                const bool copy = !r.header("x-amz-copy-source").empty();
                if (!allowed(*s, c, copy ? operation::copy_object : operation::put_object, c.bucket, c.key, "", r)) {
                    deny();
                    co_return;
                }
                if (copy) {
                    co_await copy_object(s, std::move(c), r, w);
                } else {
                    co_await put_object(s, std::move(c), r, w);
                }
                co_return;
            }
            if (m == "DELETE") {
                if (has(c, "uploadId")) {
                    if (!allowed(*s, c, operation::multipart, c.bucket, c.key, "", r)) {
                        deny();
                        co_return;
                    }
                    co_await abort_upload(s, std::move(c), w);
                    co_return;
                }
                if (!allowed(*s, c, operation::remove_object, c.bucket, c.key, version, r)) {
                    deny();
                    co_return;
                }
                co_await delete_object(s, std::move(c), r, w);
                co_return;
            }
            if (m == "POST") {
                if (!allowed(*s, c, operation::multipart, c.bucket, c.key, "", r)) {
                    deny();
                    co_return;
                }
                if (has(c, "uploads")) {
                    co_await create_upload(s, std::move(c), r, w);
                    co_return;
                }
                if (has(c, "uploadId")) {
                    co_await complete_upload(s, std::move(c), r, w);
                    co_return;
                }
                unsupported();
                co_return;
            }
            answer_error(w, c, s3_error("MethodNotAllowed", "The specified method is not allowed against this resource.", 405));
        }
    }

    namespace detail {
        // A key with an empty secret is a mistake of the program knowable
        // before the call (RULES §4 "Errors"): anyone could sign for it
        void check_keys(const vector<s3::key>& keys) {
            for (auto& k : keys) {
                if (k.secret_key.empty()) {
                    throw invalid_argument("s3::server: a key with an empty secret");
                }
            }
        }
    }

    server::server(const storage& st, const server_options& o)
    : _s(make_tracked<detail::ServerState>()) {
        detail::check_keys(o.keys);
        _s->store = detail::StorageAccess::state(st);
        _s->keys = o.keys;
        _s->authorize = o.authorize;
        _s->allow_anonymous = o.allow_anonymous;
        _s->region = o.region.empty() ? string("us-east-1") : o.region;
        std::string d = sigv4::detail::lowered(o.domain.as_string_view());
        _s->domain = string(d);
        _s->max_object = o.max_object;
        _s->max_part = o.max_part;
        _s->max_uploads = o.max_uploads;
        _s->max_uploads_per_key = o.max_uploads_per_key;
        if (o.master_key) {
            if (o.master_key->size() != 32) {
                throw invalid_argument("s3::server: the master key is 32 bytes");
            }
            _s->master.key = crypto::detail::SecretAccess::make<32>();
            std::memcpy(crypto::detail::SecretAccess::data(*_s->master.key), o.master_key->as_span().data(), 32);
            _s->master.given = true;
        }
        if (o.encrypt_all && !o.master_key) {
            throw invalid_argument("s3::server: encrypt_all needs the master key");
        }
        _s->encrypt_all = o.encrypt_all;
        _s->on_event = o.on_event;
        _s->on_error = o.on_error;
        _s->events = async::channel<event>(o.event_queue ? o.event_queue : 1);
        _s->block_when_full = o.block_when_full;
        _s->lifecycle_interval = o.lifecycle_interval > duration::zero() ? o.lifecycle_interval : hour;
        _s->clock_skew = o.clock_skew;
        _s->cors_origins = o.cors_origins;
        for (int i = 0; i < 64; ++i) {
            _s->key_locks.push_back(async::mutex());
        }
        if (_s->on_event) {
            async::go(detail::event_loop(_s->events, _s->on_event, _s->on_error));
        }
        async::go(detail::lifecycle_loop(weak_ptr<detail::ServerState>(_s), _s->lifecycle_interval, _s->stop.token()));
    }

    auto server::handler() const -> net::http::handler {
        tracked_ptr<detail::ServerState> s = _s;
        net::http::handler h([s](net::http::request r, net::http::response_writer w) -> async::task<> {
            return detail::serve(s, std::move(r), std::move(w));
        });
        net::http::detail::HandlerAccess::keep_raw_path(h);   // keys of empty segments ("a//b") reach it as they are
        return h;
    }

    auto server::events() const -> async::receive_channel<event> {
        _s->events_wanted.store(true, std::memory_order_relaxed);
        return async::receive_channel<event>(_s->events);
    }

    uint64_t server::events_dropped() const noexcept {
        return _s->dropped.load(std::memory_order_relaxed);
    }

    auto server::set_lifecycle(string_view bucket, const vector<lifecycle_rule>& rules) const -> expected<void, error> {
        // the rules made plain before the lock, published under it
        // (detail::StoreLockName)
        std::vector<detail::RulePlain> plain;
        plain.reserve(rules.size());
        for (auto& lr : rules) {
            plain.push_back(detail::RulePlain{std::string(lr.id.as_string_view()), std::string(lr.prefix.as_string_view()), lr.expire_days.value_or(-1), lr.noncurrent_expire_days.value_or(-1), lr.abort_multipart_days.value_or(-1)});
        }
        bool exists = false;
        {
            async::detail::SweepLock g(_s->store->lock, detail::StoreLockName);
            if (detail::BucketPlain* b = detail::bucket_of(*_s->store, bucket)) {
                exists = true;
                b->rules = std::move(plain);
            }
        }
        if (!exists) {
            return unexpected(error(string("NoSuchBucket"), string("The specified bucket does not exist"), 404));
        }
        return detail::save_bucket_config(_s, std::string(bucket)).wait();
    }

    void server::close() const {
        _s->closed.store(true);
        _s->events.close();
        _s->stop.request_stop();
        // the keys' secrets zeroed: the server's work with them ends here
        // (RULES 3.17); a signed request after this is refused, whatever
        // secret signed it (the lookup answers no key once closed)
        {
            std::lock_guard<std::mutex> g(_s->keys_lock);
            for (auto& k : _s->keys) {
                k.secret_key.clear();
            }
        }
        // SSE-S3's master key zeroed too, at once or by the last wrap or
        // unwrap running beside this (DESIGN 1101)
        crypto::detail::close_keys(_s->master);
    }

    namespace detail {
        async::task<expected<void, io::error>> co_serve(string address, string root, vector<s3::key> keys, async::stop_token stop) noexcept {
            auto st = storage::directory(root);
            if (!st) {
                co_return unexpected(st.error());
            }
            server_options o;
            o.keys = std::move(keys);
            server s3(*st, o);
            net::http::server srv;
            srv.max_body_bytes = 0;
            srv.route("/", s3.handler());
            if (stop.stop_possible()) {
                async::go([](net::http::server sv, async::stop_token t) -> async::task<> {
                    co_await t.stopped();
                    sv.close();
                }(srv, stop));
            }
            auto r = co_await srv.async_serve(address);
            s3.close();
            if (!r && r.error().code() == net::errc::server_closed) {
                co_return expected<void, io::error>();
            }
            co_return r;
        }
    }

    expected<void, io::error> serve(const string& address, const string& root, const vector<s3::key>& keys, async::stop_token stop) {
        detail::check_keys(keys);
        return detail::co_serve(address, root, keys, stop).wait();
    }
}

namespace sgcl::inline v1::net::s3 {
    namespace detail {
        std::string qv(const Ctx& c, const char* q) {
            return std::string(qview(c, q));
        }

        std::string_view qview(const Ctx& c, const char* q) noexcept {
            auto it = c.query.find(q);
            return it == c.query.end() ? std::string_view() : std::string_view(it->second);
        }

        void answer_xml(net::http::response_writer& w, const std::string& xml, int status) {
            w.set_status(status);
            w.set_header("Content-Type", "application/xml");
            w.write(string(xml));
        }
    }
}

namespace sgcl::inline v1::net::s3 {
    async::task<expected<void, io::error>> async_serve(string address, string root, vector<s3::key> keys, async::stop_token stop) {
        detail::check_keys(keys);
        return detail::co_serve(std::move(address), std::move(root), std::move(keys), std::move(stop));
    }
}
