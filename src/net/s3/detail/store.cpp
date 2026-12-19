//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/s3/detail/store.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/sigv4.h>
#include <src/async/sweep_lock.h>
#include <src/net/s3/detail/store.h>
#include <src/net/s3/types_state.h>
#include <src/encoding/detail/kind_values.h>
#include <src/net/s3/detail/store_state.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::s3::detail {
    std::string new_version_id(StoreState& s) {
        char head[32];
        std::snprintf(head, sizeof head, "%012llx%04x", (unsigned long long)now_ms(), unsigned(s.sequence.fetch_add(1) & 0xFFFF));
        return std::string(head) + random_hex(8);
    }

    std::string key_dir(const StoreState& s, std::string_view bucket, std::string_view key) {
        std::string h = key_hash(key);
        return s.root + "/" + std::string(bucket) + "/objects/" + h.substr(0, 2) + "/" + h;
    }

    encoding::json list_json(const std::vector<std::string>& v) {
        vector<encoding::json> out;
        for (auto& x : v) {
            out.push_back(encoding::json(string(x)));
        }
        return encoding::json::array(out);
    }

    encoding::json strings_json(const std::vector<pair<std::string, std::string>>& v) {
        vector<encoding::json> out;
        for (auto& p : v) {
            out.push_back(encoding::json::array({encoding::json(string(p.first)), encoding::json(string(p.second))}));
        }
        return encoding::json::array(out);
    }

    Segment segment_of(const encoding::json& j) {
        Segment g;
        g.blob = std::string(encoding::detail::string_or(j["blob"]).as_string_view());
        g.size = j["size"].as_uint(0);
        g.nonce = std::string(encoding::detail::string_or(j["nonce"]).as_string_view());
        return g;
    }

    encoding::json version_json(const Version& v) {
        using encoding::json;
        vector<json> segs;
        for (auto& g : v.segments) {
            segs.push_back(segment_json(g));
        }
        return json::object({{string("key"), json(string(v.key))},
                             {string("id"), json(string(v.id))},
                             {string("size"), json(v.size)},
                             {string("etag"), json(string(v.etag))},
                             {string("mtime"), json(v.mtime_ms)},
                             {string("type"), json(string(v.content_type))},
                             {string("cache"), json(string(v.cache_control))},
                             {string("disposition"), json(string(v.content_disposition))},
                             {string("encoding"), json(string(v.content_encoding))},
                             {string("language"), json(string(v.content_language))},
                             {string("expires"), json(string(v.expires))},
                             {string("meta"), strings_json(v.metadata)},
                             {string("delete_marker"), json(v.delete_marker)},
                             {string("sse"), json(int64_t(v.sse.kind))},
                             {string("wrapped"), json(string(v.sse.wrapped))},
                             {string("key_hmac"), json(string(v.sse.key_hmac))},
                             {string("key_md5"), json(string(v.sse.key_md5))},
                             {string("segments"), json::array(segs)},
                             {string("access_key"), json(string(v.access_key))},
                             {string("checksum_alg"), json(string(v.checksum_alg))},
                             {string("checksum"), json(string(v.checksum))},
                             {string("checksum_type"), json(string(v.checksum_type))},
                             {string("part_checksums"), list_json(v.part_checksums)}});
    }

    Version version_of(const encoding::json& j) {
        Version v;
        v.key = sv(j, "key");
        v.id = sv(j, "id");
        v.size = j["size"].as_uint(0);
        v.etag = sv(j, "etag");
        v.mtime_ms = j["mtime"].as_int(0);
        v.content_type = sv(j, "type");
        v.cache_control = sv(j, "cache");
        v.content_disposition = sv(j, "disposition");
        v.content_encoding = sv(j, "encoding");
        v.content_language = sv(j, "language");
        v.expires = sv(j, "expires");
        for (auto& p : j["meta"].elements()) {
            v.metadata.push_back({std::string(encoding::detail::string_or(p[0]).as_string_view()), std::string(encoding::detail::string_or(p[1]).as_string_view())});
        }
        v.delete_marker = j["delete_marker"].as_bool(false);
        v.sse.kind = uint8_t(j["sse"].as_int(0));
        v.sse.wrapped = sv(j, "wrapped");
        v.sse.key_hmac = sv(j, "key_hmac");
        v.sse.key_md5 = sv(j, "key_md5");
        for (auto& g : j["segments"].elements()) {
            v.segments.push_back(segment_of(g));
        }
        v.access_key = sv(j, "access_key");
        v.checksum_alg = sv(j, "checksum_alg");
        v.checksum = sv(j, "checksum");
        v.checksum_type = sv(j, "checksum_type");
        for (auto& p : j["part_checksums"].elements()) {
            v.part_checksums.push_back(std::string(encoding::detail::string_or(p).as_string_view()));
        }
        return v;
    }

    encoding::json bucket_json(const BucketPlain& b) {
        using encoding::json;
        vector<json> rules;
        for (auto& r : b.rules) {
            rules.push_back(json::object({{string("id"), json(string(r.id))}, {string("prefix"), json(string(r.prefix))}, {string("expire"), json(int64_t(r.expire))},
                                          {string("noncurrent"), json(int64_t(r.noncurrent))}, {string("abort"), json(int64_t(r.abort))}}));
        }
        return json::object({{string("created"), json(b.created_ms)}, {string("versioning"), json(int64_t(b.versioning))}, {string("rules"), json::array(rules)}});
    }

    encoding::json upload_json(const UploadPlain& u) {
        using encoding::json;
        vector<json> parts;
        for (auto& [n, p] : u.parts) {
            parts.push_back(json::object({{string("number"), json(int64_t(p.number))}, {string("size"), json(p.size)}, {string("etag"), json(string(p.etag))},
                                          {string("mtime"), json(p.mtime_ms)}, {string("segment"), segment_json(p.segment)},
                                          {string("checksum_alg"), json(string(p.checksum_alg))}, {string("checksum"), json(string(p.checksum))}}));
        }
        return json::object({{string("id"), json(string(u.id))}, {string("key"), json(string(u.key))}, {string("initiated"), json(u.initiated_ms)},
                             {string("proto"), version_json(u.proto)}, {string("parts"), json::array(parts)}});
    }

    UploadPlain upload_of(const encoding::json& j) {
        UploadPlain u;
        u.id = sv(j, "id");
        u.key = sv(j, "key");
        u.initiated_ms = j["initiated"].as_int(0);
        u.proto = version_of(j["proto"]);
        for (auto& p : j["parts"].elements()) {
            PartPlain x;
            x.number = int(p["number"].as_int(0));
            x.size = p["size"].as_uint(0);
            x.etag = sv(p, "etag");
            x.mtime_ms = p["mtime"].as_int(0);
            x.segment = segment_of(p["segment"]);
            x.checksum_alg = sv(p, "checksum_alg");
            x.checksum = sv(p, "checksum");
            u.parts[x.number] = std::move(x);
        }
        return u;
    }

    // rules-lint: ok short: a path
    async::task<expected<void, io::error>> write_durably(std::string path, std::string text) noexcept {
        // rules-lint: ok short: a path
        std::string tmp = path + ".tmp" + random_hex(4);
        auto f = co_await io::async_create(string(tmp));
        if (!f) {
            co_return unexpected(f.error());
        }
        auto w = co_await f->async_write(io::detail::copied_bytes(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size())));   // kept by the write (the pool): a managed copy (DESIGN 825)
        if (!w) {
            (void)f->close();
            (void)io::remove(string(tmp));
            co_return unexpected(w.error());
        }
        auto sy = co_await f->async_sync();
        (void)f->close();
        if (!sy) {
            (void)io::remove(string(tmp));
            co_return unexpected(sy.error());
        }
        auto r = co_await io::async_rename(string(tmp), string(path));
        if (!r) {
            (void)io::remove(string(tmp));
            co_return unexpected(r.error());
        }
        co_return expected<void, io::error>();
    }

    expected<void, io::error> write_durably_now(const std::string& path, std::string_view text) {
        std::string tmp = path + ".tmp" + random_hex(4);
        auto f = io::create(string(tmp));
        if (!f) {
            return unexpected(f.error());
        }
        auto w = f->write(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
        auto sy = w ? f->sync() : expected<void, io::error>(unexpected(w.error()));
        (void)f->close();
        if (!sy) {
            (void)io::remove(string(tmp));
            return unexpected(sy.error());
        }
        auto r = io::rename(string(tmp), string(path));
        if (!r) {
            (void)io::remove(string(tmp));
            return unexpected(r.error());
        }
        return expected<void, io::error>();
    }

    std::string wrap_key(span<const byte> kek, const crypto::secret<32>& data_key, std::string_view aad) {
        crypto::aes_gcm g(kek);
        std::array<unsigned char, 12> nonce;   // public: it travels with the sealed key
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(nonce.data()), nonce.size()));
        auto sealed = g.seal(span<const byte>(reinterpret_cast<const byte*>(nonce.data()), nonce.size()), data_key.bytes(), span<const byte>(reinterpret_cast<const byte*>(aad.data()), aad.size()));
        std::vector<unsigned char> all(nonce.begin(), nonce.end());
        all.insert(all.end(), reinterpret_cast<const unsigned char*>(sealed.data()), reinterpret_cast<const unsigned char*>(sealed.data()) + sealed.size());
        // rules-lint: ok K6: the sealed key, nonce, ciphertext and tag
        return std::string(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(all.data()), all.size())).as_string_view());
    }

    optional<crypto::secret<32>> unwrap_key(span<const byte> kek, std::string_view wrapped, std::string_view aad) {
        auto all = encoding::base64::standard.decode(string(wrapped));   // the nonce, the sealed key and the tag: public
        if (!all || all->size() != 12 + 32 + 16) {
            return nullopt;
        }
        crypto::aes_gcm g(kek);
        // opened in place into the secret: no vector of the plaintext (open's), no copy of it; a failed
        // open zeroes what it wrote, and the secret's destructor the rest
        auto k = crypto::detail::SecretAccess::make<32>();
        auto opened = g.open_to(span<byte>(reinterpret_cast<byte*>(crypto::detail::SecretAccess::data(k)), 32), span<const byte>(all->data(), 12),
                                span<const byte>(all->data() + 12, all->size() - 12), span<const byte>(reinterpret_cast<const byte*>(aad.data()), aad.size()));
        if (!opened || *opened != 32) {
            return nullopt;
        }
        return optional<crypto::secret<32>>(std::move(k));
    }

    std::string customer_hmac(const StoreState& s, const crypto::secret<32>& key) {
        // the key is the HMAC's message, under the public salt: hmac wipes its whole state, the buffered message
        // included, when it goes
        auto h = crypto::hmac<crypto::sha256>::of(key.bytes(), span<const byte>(reinterpret_cast<const byte*>(s.salt.data()), s.salt.size()));
        // rules-lint: ok K6: an HMAC of the key under a public salt, the stored check of the key
        return sigv4::detail::hex(h);
    }

    std::array<unsigned char, 12> block_nonce(std::string_view prefix_hex, uint32_t index) {
        std::array<unsigned char, 12> n{};
        for (size_t i = 0; i < 8 && 2 * i + 1 < prefix_hex.size(); ++i) {
            n[i] = (unsigned char)(sigv4::detail::hex_value(prefix_hex[2 * i]) * 16 + sigv4::detail::hex_value(prefix_hex[2 * i + 1]));
        }
        n[8] = (unsigned char)(index >> 24);
        n[9] = (unsigned char)(index >> 16);
        n[10] = (unsigned char)(index >> 8);
        n[11] = (unsigned char)index;
        return n;
    }

    std::string block_aad(std::string_view blob, uint32_t index, bool last) {
        std::string a(blob);
        a += '|';
        a += std::to_string(index);
        a += last ? "|1" : "|0";
        return a;
    }

    // data: a slice with its owner, which the file's write (on the pool) keeps (DESIGN 825)
    async::task<expected<void, io::error>> blob_put(tracked_ptr<BlobWriterState> w, slice<const byte> data) noexcept {
        if (w->mem) {
            const auto* p = reinterpret_cast<const unsigned char*>(data.data());
            w->mem->insert(w->mem->end(), p, p + data.size());
            co_return expected<void, io::error>();
        }
        auto r = co_await w->file->async_write(data);
        if (!r) {
            w->failed = true;
            co_return unexpected(r.error());
        }
        co_return expected<void, io::error>();
    }

    async::task<expected<void, io::error>> blob_seal_block(tracked_ptr<BlobWriterState> w, bool last) noexcept {
        crypto::aes_gcm g(w->key->bytes());
        auto nonce = block_nonce(w->nonce, w->block);
        // rules-lint: ok short: a block's AAD
        std::string aad = block_aad(w->name, w->block, last);
        vector<byte> out;   // managed: the write keeps it (DESIGN 825)
        sgcl::detail::VectorOverwrite::resize(out, w->pending.size() + SseTag);   // every byte sealed into
        g.seal_to(span<byte>(out.data(), out.size()), span<const byte>(reinterpret_cast<const byte*>(nonce.data()), nonce.size()),
                  span<const byte>(reinterpret_cast<const byte*>(w->pending.data()), w->pending.size()), span<const byte>(reinterpret_cast<const byte*>(aad.data()), aad.size()));
        w->wipe_pending();   // sealed: the plaintext zeroed, the room kept for the next block
        ++w->block;
        co_return co_await blob_put(w, out.as_slice());
    }

    async::task<expected<void, io::error>> blob_write(tracked_ptr<BlobWriterState> w, slice<const byte> data) noexcept {
        w->size += data.size();
        if (!w->encrypted) {
            co_return co_await blob_put(w, std::move(data));
        }
        const unsigned char* p = reinterpret_cast<const unsigned char*>(data.data());
        size_t n = data.size();
        while (n > 0) {
            // a full block is sealed once more bytes come: until then it may be the last
            if (w->pending.size() == SseBlock) {
                auto r = co_await blob_seal_block(w, false);
                if (!r) {
                    co_return r;
                }
            }
            size_t take = std::min(n, SseBlock - w->pending.size());
            w->pending.append(reinterpret_cast<const char*>(p), take);
            p += take;
            n -= take;
        }
        co_return expected<void, io::error>();
    }

    async::task<expected<Segment, io::error>> blob_finish(tracked_ptr<BlobWriterState> w) noexcept {
        // the last block, its flag in the associated data (an empty blob has none)
        if (w->encrypted && !w->pending.empty()) {
            auto r = co_await blob_seal_block(w, true);
            if (!r) {
                w->key.reset();
                co_return unexpected(r.error());
            }
        }
        // every block sealed: the data key's work in this writer ends here (RULES 3.17)
        w->key.reset();
        if (w->mem) {
            // the entry's node made before the lock and published under it
            // (store.h: StoreLockName)
            decltype(w->store->blobs) one;
            one.emplace(w->name, w->mem);
            auto node = one.extract(one.begin());
            {
                async::detail::SweepLock g(w->store->lock, StoreLockName);
                auto in = w->store->blobs.insert(std::move(node));
                if (!in.inserted) {
                    in.position->second = in.node.mapped();
                }
            }
            co_return blob_segment(*w);
        }
        auto sy = co_await w->file->async_sync();
        (void)w->file->close();
        if (!sy) {
            (void)io::remove(string(w->tmp));
            co_return unexpected(sy.error());
        }
        auto r = co_await io::async_rename(string(w->tmp), string(w->store->root + "/" + w->name));
        if (!r) {
            (void)io::remove(string(w->tmp));
            co_return unexpected(r.error());
        }
        co_return blob_segment(*w);
    }

    void blob_abandon(BlobWriterState& w) noexcept {
        w.key.reset();
        w.wipe_pending();
        if (w.file) {
            (void)w.file->close();
            (void)io::remove(string(w.tmp));
        }
    }

    constinit std::atomic<void (*)(const BlobWriterState&)> blob_begin_failed_test_hook = {nullptr};

    namespace {
        // The data key goes into the writer only once nothing in blob_begin can fail: a failed mkdir or
        // create drops the state, which nobody can abandon, and so would keep the key until the sweep;
        // left in the coroutine's parameter, it is zeroed when the frame goes (RULES 3.17, "an error")
        void blob_take_key(BlobWriterState& w, optional<crypto::secret<32>>& key) {
            if (key) {
                w.encrypted = true;
                w.key = std::move(key);   // the move zeroes the parameter's copy
                w.nonce = random_hex(8);
                w.pending.reserve(SseBlock);
            }
        }
    }

    // rules-lint: ok short: a directory
    async::task<expected<tracked_ptr<BlobWriterState>, io::error>> blob_begin(tracked_ptr<StoreState> s, std::string dir, optional<crypto::secret<32>> key) noexcept {
        tracked_ptr w = make_tracked<BlobWriterState>();
        w->store = s;
        // rules-lint: ok short: an id
        std::string id = random_hex(16);
        if (s->memory) {
            w->name = id;
            w->mem = make_tracked<MemBlob>();
            blob_take_key(*w, key);
            co_return w;
        }
        w->name = dir + "/" + id + ".data";
        auto made = co_await io::async_mkdir_all(string(s->root + "/" + dir));
        if (!made) {
            if (auto hook = blob_begin_failed_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(*w);
            }
            co_return unexpected(made.error());
        }
        w->tmp = s->root + "/" + dir + "/" + id + ".tmp";
        auto f = co_await io::async_create(string(w->tmp));
        if (!f) {
            if (auto hook = blob_begin_failed_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(*w);
            }
            co_return unexpected(f.error());
        }
        w->file = *f;
        blob_take_key(*w, key);
        co_return w;
    }

    void Removals::run() {
        for (auto& f : files) {
            (void)io::remove(string(f));
        }
        for (auto& t : trees) {
            (void)io::remove_all(string(t));
        }
        files.clear();
        trees.clear();
    }

    void blob_remove(StoreState& s, const Segment& g, Removals& later) {
        if (s.memory) {
            s.blobs.erase(g.blob);
            return;
        }
        later.files.push_back(s.root + "/" + g.blob);
    }

    namespace {
        // A read that fails ends the reader's work: its data key zeroed (RULES 3.17)
        io::error read_failed(ObjectReaderState& r, io::error e) noexcept {
            r.key.reset();
            return e;
        }
    }

    // B is the async form's slice (the frame holds its owner) or the
    // synchronous form's span, lent by a caller that waits for the read's
    // end (DESIGN 825 point 2, 833)
    template<class B>
    static async::task<expected<size_t, io::error>> object_read_into(tracked_ptr<ObjectReaderState> r, B out) noexcept {
        if (r->pos >= r->end || out.empty()) {
            co_return size_t(0);
        }
        // the segment of pos
        uint64_t start = 0;
        size_t i = 0;
        for (; i < r->segments.size(); ++i) {
            if (r->pos < start + r->segments[i].size) {
                break;
            }
            start += r->segments[i].size;
        }
        if (i == r->segments.size()) {
            co_return size_t(0);
        }
        const Segment& g = r->segments[i];
        if (r->seg != i) {
            r->seg = i;
            r->seg_start = start;
            r->cached_block = -1;
            r->file = nullopt;
            r->mem = nullptr;
            if (r->store->memory) {
                {
                    async::detail::SweepLock lk(r->store->lock, StoreLockName);
                    auto it = r->store->blobs.find(g.blob);
                    if (it != r->store->blobs.end()) {
                        r->mem = it->second;
                    }
                }
                if (!r->mem) {   // its error made after the lock
                    co_return unexpected(read_failed(*r, io::error(error_code(ENOENT, std::system_category()), "s3 read", string(g.blob))));
                }
            } else {
                auto f = co_await io::async_open(string(r->store->root + "/" + g.blob));
                if (!f) {
                    co_return unexpected(read_failed(*r, f.error()));
                }
                r->file = *f;
            }
        }
        const uint64_t in_seg = r->pos - r->seg_start;
        const uint64_t room = std::min<uint64_t>({uint64_t(out.size()), g.size - in_seg, r->end - r->pos});
        if (!r->encrypted || g.nonce.empty()) {
            size_t n = 0;
            if (r->mem) {
                n = size_t(std::min<uint64_t>(room, r->mem->size() - std::min<uint64_t>(in_seg, r->mem->size())));
                if (n) {
                    copy_bytes(out.data(), r->mem->data() + in_seg, n);
                }
            } else {
                expected<size_t, io::error> got;
                if constexpr (std::is_same_v<B, slice<byte>>) {
                    got = co_await r->file->async_read_at(out.first(size_t(room)), in_seg);   // the slice with its owner
                } else {
                    got = r->file->read_at(out.first(size_t(room)), in_seg);   // the waiting caller's memory: read here, a span never reaches the pool (DESIGN 825)
                }
                if (!got) {
                    co_return unexpected(got.error());
                }
                n = *got;
            }
            if (n == 0) {
                co_return unexpected(io::error(io::errc::unexpected_eof, "s3 read", string(g.blob)));
            }
            r->pos += n;
            co_return n;
        }
        // encrypted: the block of in_seg decrypted (one kept)
        const uint64_t block = in_seg / SseBlock;
        if (int64_t(block) != r->cached_block) {
            if (!r->key) {
                // the key was zeroed by an earlier failure: the reader's work has ended
                co_return unexpected(io::error(error_code(EBADMSG, std::system_category()), "s3 read", string("a reader that failed")));
            }
            const uint64_t blocks = (g.size + SseBlock - 1) / SseBlock;
            const bool last = block + 1 == blocks;
            const size_t plain_len = last ? size_t(g.size - block * SseBlock) : SseBlock;
            vector<byte> sealed;   // managed: the file's reads run on the pool and are given a slice with its owner (DESIGN 825)
            sgcl::detail::VectorOverwrite::resize(sealed, plain_len + SseTag);   // every byte read or copied before it is opened
            const uint64_t at = block * (SseBlock + SseTag);
            if (r->mem) {
                if (at + sealed.size() > r->mem->size()) {
                    co_return unexpected(read_failed(*r, io::error(io::errc::unexpected_eof, "s3 read", string(g.blob))));
                }
                copy_bytes(sealed.data(), r->mem->data() + at, sealed.size());
            } else {
                size_t got = 0;
                while (got < sealed.size()) {
                    auto n = co_await r->file->async_read_at(sealed.as_slice(got), at + got);
                    if (!n) {
                        co_return unexpected(read_failed(*r, n.error()));
                    }
                    if (*n == 0) {
                        co_return unexpected(read_failed(*r, io::error(io::errc::unexpected_eof, "s3 read", string(g.blob))));
                    }
                    got += *n;
                }
            }
            crypto::aes_gcm cipher(r->key->bytes());
            auto nonce = block_nonce(g.nonce, uint32_t(block));
            std::string aad = block_aad(g.blob, uint32_t(block), last);
            r->plain.resize(plain_len);
            auto ok = cipher.open_to(span<byte>(reinterpret_cast<byte*>(r->plain.data()), r->plain.size()), span<const byte>(reinterpret_cast<const byte*>(nonce.data()), nonce.size()),
                                     span<const byte>(reinterpret_cast<const byte*>(sealed.data()), sealed.size()), span<const byte>(reinterpret_cast<const byte*>(aad.data()), aad.size()));
            if (!ok) {
                co_return unexpected(read_failed(*r, io::error(error_code(EBADMSG, std::system_category()), "s3 read", string("a block that does not decrypt"))));
            }
            r->cached_block = int64_t(block);
        }
        const size_t off = size_t(in_seg - block * SseBlock);
        const size_t n = size_t(std::min<uint64_t>(room, r->plain.size() - off));
        copy_bytes(out.data(), r->plain.data() + off, n);
        r->pos += n;
        if (r->pos >= r->end) {
            // the last byte given: the key's work in this reader ends here (RULES 3.17)
            r->key.reset();
        }
        co_return n;
    }

    async::task<expected<size_t, io::error>> object_read(tracked_ptr<ObjectReaderState> r, slice<byte> out) noexcept {
        return object_read_into(std::move(r), std::move(out));
    }

    async::task<expected<size_t, io::error>> object_read_lent(tracked_ptr<ObjectReaderState> r, span<byte> out) noexcept {
        return object_read_into(std::move(r), out);
    }

    io::reader object_reader(tracked_ptr<StoreState> s, const Version& v, optional<crypto::secret<32>> key, uint64_t first, uint64_t last_plus_one) {
        tracked_ptr r = make_tracked<ObjectReaderState>();
        r->store = s;
        r->segments = v.segments;
        r->encrypted = key.has_value();
        if (key && first < last_plus_one) {
            r->key = std::move(key);   // taken over (the move zeroes the parameter's copy); kept only if a byte is to be read
        }
        r->pos = first;
        r->end = last_plus_one;
        return io::reader(ObjectReader(r));
    }

    // rules-lint: ok short: a bucket's name
    async::task<expected<void, io::error>> save_bucket(tracked_ptr<StoreState> s, std::string bucket, std::string text) noexcept {
        if (s->memory) {
            co_return expected<void, io::error>();
        }
        co_return co_await write_durably(s->root + "/" + bucket + "/bucket.json", std::move(text));
    }

    // rules-lint: ok short: a bucket's name
    async::task<expected<void, io::error>> save_version(tracked_ptr<StoreState> s, std::string bucket, Version v) noexcept {
        if (s->memory) {
            co_return expected<void, io::error>();
        }
        // rules-lint: ok short: a directory
        std::string dir = key_dir(*s, bucket, v.key);
        auto made = co_await io::async_mkdir_all(string(dir));
        if (!made) {
            co_return unexpected(made.error());
        }
        // rules-lint: ok one version's JSON, written to disk: no suspension a peer holds
        std::string text(version_json(v).to_string().as_string_view());
        co_return co_await write_durably(dir + "/" + v.id + ".meta", std::move(text));
    }

    void remove_version_file(StoreState& s, std::string_view bucket, const Version& v, Removals& later) {
        if (s.memory) {
            return;
        }
        later.files.push_back(key_dir(s, bucket, v.key) + "/" + v.id + ".meta");
    }

    // rules-lint: ok short: a bucket's name
    async::task<expected<void, io::error>> save_upload(tracked_ptr<StoreState> s, std::string bucket, UploadPlain u) noexcept {
        if (s->memory) {
            co_return expected<void, io::error>();
        }
        // rules-lint: ok short: a directory
        std::string dir = s->root + "/" + bucket + "/uploads/" + u.id;
        auto made = co_await io::async_mkdir_all(string(dir));
        if (!made) {
            co_return unexpected(made.error());
        }
        // rules-lint: ok one upload's JSON, written to disk: no suspension a peer holds
        std::string text(upload_json(u).to_string().as_string_view());
        co_return co_await write_durably(dir + "/upload.json", std::move(text));
    }

    void remove_upload_files(StoreState& s, std::string_view bucket, std::string_view id, Removals& later) {
        if (s.memory) {
            return;
        }
        later.trees.push_back(s.root + "/" + std::string(bucket) + "/uploads/" + std::string(id));
    }

    expected<void, io::error> load_directory(StoreState& s) {
        auto made = io::mkdir_all(string(s.root));
        if (!made) {
            return unexpected(made.error());
        }
        std::string format_path = s.root + "/format";
        if (auto f = read_text(format_path)) {
            if (f->rfind("sgcl-s3 1", 0) != 0) {
                return unexpected(io::error(error_code(EINVAL, std::system_category()), "s3 storage", string(format_path)));
            }
        } else {
            auto w = write_durably_now(format_path, "sgcl-s3 1\n");
            if (!w) {
                return unexpected(w.error());
            }
        }
        std::string salt_path = s.root + "/salt";
        if (auto t = read_text(salt_path); t && t->size() == 64) {
            for (size_t i = 0; i < 32; ++i) {
                s.salt[i] = (unsigned char)(sigv4::detail::hex_value((*t)[2 * i]) * 16 + sigv4::detail::hex_value((*t)[2 * i + 1]));
            }
        } else {
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(s.salt.data()), s.salt.size()));
            auto w = write_durably_now(salt_path, sigv4::detail::hex(s.salt.data(), s.salt.size()));
            if (!w) {
                return unexpected(w.error());
            }
        }
        auto entries = io::read_dir(string(s.root));
        if (!entries) {
            return unexpected(entries.error());
        }
        for (auto& e : *entries) {
            if (!e.is_directory() || !valid_bucket(e.name.as_string_view())) {
                continue;
            }
            std::string name(e.name.as_string_view());
            auto bj = read_text(s.root + "/" + name + "/bucket.json");
            if (!bj) {
                continue;
            }
            auto j = encoding::json::parse(string(*bj));
            if (!j) {
                continue;
            }
            BucketPlain b;
            b.name = name;
            b.created_ms = (*j)["created"].as_int(0);
            b.versioning = int((*j)["versioning"].as_int(0));
            for (auto& r : (*j)["rules"].elements()) {
                b.rules.push_back(RulePlain{sv(r, "id"), sv(r, "prefix"), int(r["expire"].as_int(-1)), int(r["noncurrent"].as_int(-1)), int(r["abort"].as_int(-1))});
            }
            std::vector<std::string> referenced;
            // the versions
            std::string objects = s.root + "/" + name + "/objects";
            if (auto h2s = io::read_dir(string(objects))) {
                for (auto& h2 : *h2s) {
                    auto hs = io::read_dir(h2.path);
                    if (!hs) {
                        continue;
                    }
                    for (auto& h : *hs) {
                        auto files = io::read_dir(h.path);
                        if (!files) {
                            continue;
                        }
                        for (auto& f : *files) {
                            std::string fname(f.name.as_string_view());
                            if (fname.size() > 5 && fname.substr(fname.size() - 5) == ".meta") {
                                auto t = read_text(std::string(f.path.as_string_view()));
                                if (!t) {
                                    continue;
                                }
                                auto vj = encoding::json::parse(string(*t));
                                if (!vj) {
                                    continue;
                                }
                                Version v = version_of(*vj);
                                for (auto& g : v.segments) {
                                    referenced.push_back(g.blob);
                                }
                                b.keys[v.key].push_back(std::move(v));
                            }
                        }
                    }
                }
            }
            for (auto& [k, vs] : b.keys) {
                std::sort(vs.begin(), vs.end(), [](const Version& a, const Version& c) { return a.mtime_ms != c.mtime_ms ? a.mtime_ms > c.mtime_ms : a.id > c.id; });
            }
            // the uploads
            if (auto ups = io::read_dir(string(s.root + "/" + name + "/uploads"))) {
                for (auto& u : *ups) {
                    auto t = read_text(std::string(u.path.as_string_view()) + "/upload.json");
                    if (!t) {
                        continue;
                    }
                    auto uj = encoding::json::parse(string(*t));
                    if (!uj) {
                        continue;
                    }
                    UploadPlain up = upload_of(*uj);
                    for (auto& [n, p] : up.parts) {
                        referenced.push_back(p.segment.blob);
                    }
                    upload_enter(b, std::move(up));
                }
            }
            // what no description refers to: a write that never committed
            std::sort(referenced.begin(), referenced.end());
            auto sweep = [&](const std::string& dir) {
                (void)io::walk_dir(string(dir), [&](const io::directory_entry& f, const optional<io::error>&) {
                    std::string_view n = f.name.as_string_view();
                    bool data = n.size() > 5 && n.substr(n.size() - 5) == ".data";
                    bool tmp = n.find(".tmp") != std::string_view::npos;
                    if (tmp || data) {
                        std::string rel = std::string(f.path.as_string_view()).substr(s.root.size() + 1);
                        if (tmp || !std::binary_search(referenced.begin(), referenced.end(), rel)) {
                            (void)io::remove(f.path);
                        }
                    }
                    return io::walk_action::next;
                });
            };
            sweep(objects);
            sweep(s.root + "/" + name + "/uploads");
            s.buckets[name] = std::move(b);
        }
        return expected<void, io::error>();
    }
}
