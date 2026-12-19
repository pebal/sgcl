//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/crypto/secure_zero.h>

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/json.h>
#include <src/encoding/detail/kind_values.h>
#include <sgcl/io/file.h>
#include <sgcl/time/datetime.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The server's storage: an index of buckets, keys and their versions held
// in memory (std containers of plain data inside the managed state), the
// bytes of each version in blobs — files of a directory, written to a
// temporary name, synced and renamed, or vectors in memory — and each
// version's description beside them (a JSON file whose rename is the
// version's commit). Encryption at rest: a version's bytes in blocks of
// 64 KB, each sealed by AES-256-GCM under the version's data key
namespace sgcl::inline v1::net::s3::detail {
    inline constexpr size_t SseBlock = 64 * 1024;
    inline constexpr size_t SseTag = 16;

    // The encryption of a version: 0 none, 1 SSE-S3 (its data key wrapped
    // by the server's master key), 2 SSE-C (wrapped by the client's key,
    // the key known again by an HMAC of it)
    struct SseInfo {
        uint8_t kind = 0;
        std::string wrapped;     // base64 of nonce ‖ sealed data key
        std::string key_hmac;    // SSE-C: hex HMAC-SHA256 of the client's key under the store's salt
        std::string key_md5;     // SSE-C: base64 MD5 of the client's key, echoed back
    };

    // A run of a version's bytes in one blob
    struct Segment {
        std::string blob;        // a file's path under the root, or a memory blob's name
        uint64_t size = 0;       // of plaintext
        std::string nonce;       // the blocks' 8-byte nonce prefix, hex; "" when not encrypted
    };

    struct Version {
        std::string key;
        std::string id;          // "null": the version of an unversioned bucket
        uint64_t size = 0;
        std::string etag;
        int64_t mtime_ms = 0;
        std::string content_type;
        std::string cache_control;
        std::string content_disposition;
        std::string content_encoding;
        std::string content_language;
        std::string expires;
        std::vector<pair<std::string, std::string>> metadata;
        bool delete_marker = false;
        SseInfo sse;
        std::vector<Segment> segments;
        std::string access_key;
        std::string checksum_alg;    // "CRC32", "CRC32C", "CRC64NVME", "SHA1", "SHA256"; "" : none kept
        std::string checksum;        // base64; of a composite multipart checksum "<base64>-<parts>"
        std::string checksum_type;   // "FULL_OBJECT" or "COMPOSITE"
        std::vector<std::string> part_checksums;   // a multipart object's: each part's (base64), for GET ?partNumber=
    };

    struct PartPlain {
        int number = 0;
        uint64_t size = 0;
        std::string etag;        // hex MD5
        int64_t mtime_ms = 0;
        Segment segment;
        std::string checksum_alg;   // the part's checksum, as Version's
        std::string checksum;
    };

    struct UploadPlain {
        std::string id;
        std::string key;
        int64_t initiated_ms = 0;
        Version proto;           // the content fields, the metadata, the encryption the upload was begun with
        std::map<int, PartPlain> parts;
        bool completing = false;   // claimed by a CompleteMultipartUpload in flight (memory only: never saved)
        int saving = 0;            // its upload.json being written (a part's upload, the creation): not completed or aborted meanwhile
    };

    struct RulePlain {
        std::string id;
        std::string prefix;
        int expire = -1;
        int noncurrent = -1;
        int abort = -1;
    };

    struct BucketPlain {
        std::string name;
        int64_t created_ms = 0;
        int versioning = 0;      // 0 never set, 1 enabled, 2 suspended
        std::vector<RulePlain> rules;
        // the versions of each key, the newest first; both maps looked up by
        // a view of the request's text (DESIGN 1429)
        std::map<std::string, std::vector<Version>, std::less<>> keys;
        std::map<std::string, UploadPlain, std::less<>> uploads;
        // The unfinished uploads of each access key that began them ("" : the
        // anonymous callers, one client), a row while the key has one, so
        // at most as many rows as uploads (DESIGN 1248); never hashed, the
        // names come from the requests. Changed only by upload_enter and
        // upload_leave
        std::map<std::string, size_t, std::less<>> upload_keys;
    };

    // An upload entered into its bucket's index, counted for the key that
    // began it
    inline UploadPlain& upload_enter(BucketPlain& b, UploadPlain u) {
        ++b.upload_keys[u.proto.access_key];
        UploadPlain& at = b.uploads[u.id];
        at = std::move(u);
        return at;
    }

    // An upload gone from its bucket's index (completed, aborted, expired,
    // its creation failed): its key's place given back, the key's row
    // dropped with its last upload
    inline void upload_leave(BucketPlain& b, std::map<std::string, UploadPlain, std::less<>>::iterator it) noexcept {
        if (auto k = b.upload_keys.find(it->second.proto.access_key); k != b.upload_keys.end() && --k->second == 0) {
            b.upload_keys.erase(k);
        }
        b.uploads.erase(it);
    }

    // The unfinished uploads a key holds in a bucket
    inline size_t upload_count(const BucketPlain& b, std::string_view access_key) noexcept {
        auto k = b.upload_keys.find(access_key);
        return k == b.upload_keys.end() ? 0 : k->second;
    }

    struct StoreState;   // src/net/s3/detail/store_state.h (the library's alone)

    struct StoreAccess;

    // ---- names, times, ids

    inline int64_t now_ms() noexcept {
        return time::now().unix_milli();
    }

    inline std::string random_hex(size_t bytes) {
        std::vector<unsigned char> b(bytes);
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(b.data()), b.size()));
        // rules-lint: ok K6: a random id, public
        return sigv4::detail::hex(b.data(), b.size());
    }

    // A version id: the milliseconds, a sequence, random; ordered by time
    SGCL_API std::string new_version_id(StoreState& s);

    inline std::string key_hash(std::string_view key) {
        return sigv4::detail::sha256_hex(key);
    }

    SGCL_API std::string key_dir(const StoreState& s, std::string_view bucket, std::string_view key);

    // ---- the description of a version as JSON

    SGCL_API encoding::json list_json(const std::vector<std::string>& v);

    SGCL_API encoding::json strings_json(const std::vector<pair<std::string, std::string>>& v);

    inline encoding::json segment_json(const Segment& g) {
        return encoding::json::object({{string("blob"), encoding::json(string(g.blob))}, {string("size"), encoding::json(g.size)}, {string("nonce"), encoding::json(string(g.nonce))}});
    }

    SGCL_API Segment segment_of(const encoding::json& j);

    SGCL_API encoding::json version_json(const Version& v);

    inline std::string sv(const encoding::json& j, const char* name) {
        return std::string(encoding::detail::string_or(j[string(name)]).as_string_view());
    }

    SGCL_API Version version_of(const encoding::json& j);

    SGCL_API encoding::json bucket_json(const BucketPlain& b);

    SGCL_API encoding::json upload_json(const UploadPlain& u);

    SGCL_API UploadPlain upload_of(const encoding::json& j);

    // ---- files

    // A small file written whole: to a temporary name, synced, renamed
    SGCL_API async::task<expected<void, io::error>> write_durably(std::string path, std::string text) noexcept;

    // The same on the calling thread (a storage opened, perhaps on a worker:
    // no task waited for)
    SGCL_API expected<void, io::error> write_durably_now(const std::string& path, std::string_view text);

    inline expected<std::string, io::error> read_text(const std::string& path) {
        auto b = io::read_file(string(path));
        if (!b) {
            return unexpected(b.error());
        }
        return std::string(reinterpret_cast<const char*>(b->data()), b->size());
    }

    // ---- keys of encryption

    // Every key here is a secret (RULES 3.17, DESIGN 779): an object's data
    // key and an SSE-C key are crypto::secret<32>, zeroed by their own
    // destructor, moved along and cloned only by name

    // The data key sealed under kek (AES-256-GCM, a random nonce, the
    // object's bucket/key as associated data): base64 of nonce ‖ sealed ‖ tag
    SGCL_API std::string wrap_key(span<const byte> kek, const crypto::secret<32>& data_key, std::string_view aad);

    // The data key opened straight into the secret it returns (open_to):
    // no other copy of it; none when it does not open
    SGCL_API optional<crypto::secret<32>> unwrap_key(span<const byte> kek, std::string_view wrapped, std::string_view aad);

    // HMAC-SHA256 of an SSE-C key under the store's salt, hex: what a version
    // keeps to tell the right key, never the key
    SGCL_API std::string customer_hmac(const StoreState& s, const crypto::secret<32>& key);

    // The nonce of a block: the segment's prefix ‖ the block's index, big endian
    SGCL_API std::array<unsigned char, 12> block_nonce(std::string_view prefix_hex, uint32_t index);

    // A block's associated data: the blob's name ‖ its index ‖ whether last
    SGCL_API std::string block_aad(std::string_view blob, uint32_t index, bool last);

    // ---- writing a blob

    // A blob of the memory mode: its bytes in a managed buffer (the collector counts them), written by one
    // writer, then only read: shared by the store's table and the readers that began on it (a blob removed or
    // replaced stays whole for them)
    using MemBlob = vector<unsigned char>;

    struct BlobWriterState {
        tracked_ptr<StoreState> store;
        // plain: a name (the segment's blob) (DESIGN 886)
        std::string name;            // the segment's blob
        // plain: a name (the temporary path) (DESIGN 886)
        std::string tmp;             // disk: the temporary path
        optional<io::file> file;
        tracked_ptr<MemBlob> mem;    // memory mode: the blob being written, the store's once finished
        bool encrypted = false;
        // The data key, a secret (RULES 3.17): reset (zeroed) once the last
        // block is sealed (blob_finish) or the blob abandoned (blob_abandon),
        // by the sweep's destructor for a writer dropped otherwise
        optional<crypto::secret<32>> key;
        // plain: the blocks' nonce prefix, 16 hex digits (DESIGN 886)
        std::string nonce;           // hex prefix
        uint32_t block = 0;
        // plain: the plaintext of the block in progress, at most SseBlock (64 KB, reserved once: never grown), zeroed when sealed, when the blob is abandoned, and by the sweep's destructor for a writer dropped otherwise (DESIGN 886; RULES 3.17)
        std::string pending;         // encrypted: plaintext of the block in progress
        uint64_t size = 0;
        bool failed = false;

        BlobWriterState() = default;
        BlobWriterState(const BlobWriterState&) = delete;
        BlobWriterState& operator=(const BlobWriterState&) = delete;

        ~BlobWriterState() {
            wipe_pending();
        }

        // The block in progress zeroed and emptied, its room kept
        void wipe_pending() noexcept {
            if (!pending.empty()) {
                crypto::detail::secure_zero(pending.data(), pending.size());
            }
            pending.clear();
        }
    };

    SGCL_API async::task<expected<void, io::error>> blob_put(tracked_ptr<BlobWriterState> w, slice<const byte> data) noexcept;

    SGCL_API async::task<expected<void, io::error>> blob_seal_block(tracked_ptr<BlobWriterState> w, bool last) noexcept;

    // Bytes appended to the blob (sealed a block at a time when encrypted)
    SGCL_API async::task<expected<void, io::error>> blob_write(tracked_ptr<BlobWriterState> w, slice<const byte> data) noexcept;

    inline Segment blob_segment(const BlobWriterState& w) {
        return Segment{w.name, w.size, w.nonce};
    }

    // The blob finished: the last block sealed, the file synced and renamed
    // to its name; a memory blob kept under its name
    SGCL_API async::task<expected<Segment, io::error>> blob_finish(tracked_ptr<BlobWriterState> w) noexcept;

    // The blob given up: its file closed and removed, its data key zeroed
    SGCL_API void blob_abandon(BlobWriterState& w) noexcept;

    // A new blob in the directory of a key (dir relative to the root) or in
    // memory; encrypted under key when one is given, the key taken into the
    // writer only once nothing can fail (a failure leaves it in the parameter)
    SGCL_API async::task<expected<tracked_ptr<BlobWriterState>, io::error>> blob_begin(tracked_ptr<StoreState> s, std::string dir, optional<crypto::secret<32>> key) noexcept;

    // Test hook (tests/net/s3/sse_keys.cpp): the writer's state a failed
    // blob_begin drops, seen before it goes
    SGCL_API extern constinit std::atomic<void (*)(const BlobWriterState&)> blob_begin_failed_test_hook;

    // The store's lock (StoreState::lock) is one a destructor the sweep runs
    // takes (~CompletingClaim), so nothing under it allocates managed memory
    // (RULES 3.8, DESIGN 1233): a section reads and changes the index, plain
    // memory, and decides; the errors it answers, the files it removes and
    // the text it builds come after it. Its name in the check of a build
    // with assertions (src/async/sweep_lock.h)
    inline constexpr const char* StoreLockName = "s3's store lock";

    // What a section under the store's lock lets go of on disk, removed
    // after the lock: io's calls make a string of the path, and an error
    // when they fail. In memory a blob's entry goes under the lock, an erase
    // that makes nothing
    struct Removals {
        std::vector<std::string> files;   // plain: paths, each removed by io::remove
        std::vector<std::string> trees;   // plain: directories, each removed by io::remove_all

        // After the lock: every file and tree removed (failures ignored, as
        // the removals under the lock ignored them)
        SGCL_API void run();
    };

    // Under the store's lock: a blob removed (what no version refers to any
    // more), its file left to `later` on disk
    SGCL_API void blob_remove(StoreState& s, const Segment& g, Removals& later);

    // ---- reading a version's bytes

    struct ObjectReaderState;   // src/net/s3/detail/store_state.h (the library's alone)

    SGCL_API async::task<expected<size_t, io::error>> object_read(tracked_ptr<ObjectReaderState> r, slice<byte> out) noexcept;

    // The same into memory the caller lends and keeps to the read's end: the
    // synchronous read's, which waits for it (DESIGN 825 point 2)
    SGCL_API async::task<expected<size_t, io::error>> object_read_lent(tracked_ptr<ObjectReaderState> r, span<byte> out) noexcept;

    class ObjectReader : public io::mixin::reader<ObjectReader> {
    public:
        using families = sgcl::families<io::family::reader>;

        explicit ObjectReader(tracked_ptr<ObjectReaderState> s) noexcept
        : _s(std::move(s)) {
        }

        expected<size_t, io::error> read(span<byte> out) {
            return object_read_lent(_s, out).wait();
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            return object_read(_s, out);
        }

    private:
        tracked_ptr<ObjectReaderState> _s;
    };

    // A reader of a version's bytes first..last (inclusive), its blocks
    // decrypted with the data key when it is encrypted; the key taken over
    // and zeroed once the last byte is read or a read fails
    SGCL_API io::reader object_reader(tracked_ptr<StoreState> s, const Version& v, optional<crypto::secret<32>> key, uint64_t first, uint64_t last_plus_one);

    // ---- opening and saving the index

    SGCL_API async::task<expected<void, io::error>> save_bucket(tracked_ptr<StoreState> s, std::string bucket, std::string text) noexcept;

    SGCL_API async::task<expected<void, io::error>> save_version(tracked_ptr<StoreState> s, std::string bucket, Version v) noexcept;

    // Under the store's lock: a version's description left to `later` (disk)
    SGCL_API void remove_version_file(StoreState& s, std::string_view bucket, const Version& v, Removals& later);

    SGCL_API async::task<expected<void, io::error>> save_upload(tracked_ptr<StoreState> s, std::string bucket, UploadPlain u) noexcept;

    // Under the store's lock: an upload's directory left to `later` (disk)
    SGCL_API void remove_upload_files(StoreState& s, std::string_view bucket, std::string_view id, Removals& later);

    // The index read back from a directory: every bucket's bucket.json, every
    // version's .meta, every upload; what no description refers to (a blob
    // of a write that never committed, a temporary file) removed
    SGCL_API expected<void, io::error> load_directory(StoreState& s);
}
