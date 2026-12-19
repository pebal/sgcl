//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// uploads.h: tus 1.0 (the protocol's text on disk) and the IETF's resumable
// uploads, draft-ietf-httpbis-resumable-upload-14 (interop version 10, its
// text on disk; interop version 6 taken too, the one tusd speaks, with the
// same fields), server and client
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/decision.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/http/uploads.h>
#include <src/encoding/detail/kind_values.h>
#include <sgcl/net/http/problem.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/delay_queue.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/time/datetime.h>
#include <src/io/fs_file_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/uploads_state.h>
#include <src/net/detail/thrown.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        inline constexpr std::string_view TusVersion = "1.0.0";
        inline constexpr std::string_view InteropVersion = "10";        // draft-14's (Appendix B)
        inline constexpr std::string_view InteropVersionTusd = "6";     // tusd's (it takes 3 to 6): the same fields and rules here
        inline constexpr size_t UploadMetadataMax = 4096;
        // what an append writes in one call (one hop to the blocking pool):
        // 256 KiB; 64 KiB was 5-22 % behind tusd unsynced, this 15-20 % ahead
        inline constexpr size_t UploadBlock = 262144;

        constinit std::atomic<uint64_t> upload_syncs = 0;

        struct Upload {
            string id;
            optional<uint64_t> length;   // declared (none: deferred, or not yet known)
            uint64_t offset = 0;         // acknowledged: written and synced
            bool complete = false;
            bool busy = false;           // an append runs
            bool gone = false;           // out of the table (deleted, expired, deactivated, evicted): a running append neither moves nor completes it
            string metadata;             // tus's Upload-Metadata as given
            string client;               // whose share of max_uploads_per_client it counts in while unfinished (empty: none, one taken in from the storage)
            async::delay_queue<string>::key expiry;
            time::datetime expires;
        };

        struct UploadsState {
            io::fs storage;
            upload_options options;
            std::mutex lock;
            sorted_map<string, tracked_ptr<Upload>> table;   // by id (ours: 32 hex), under the lock
            size_t unfinished = 0;       // entries of the table not complete: at most max_uploads
            sorted_map<string, size_t> clients;   // a client's unfinished uploads (at most max_uploads_per_client), a client without any out
            size_t finished = 0;         // complete ones, kept for HEAD and the completing append's replay: at most max_uploads
            deque<string> completions;   // the complete ones' ids in the order they completed (stale ids among them, at most 2 x max_uploads)
            sorted_set<string> held;     // ids out of the table whose record or files are not removed yet (by the releaser outside the lock, or by a holder when it lets go): never taken in again
            uint64_t releases = 0;       // the uploads released so far: a find_upload that read a record while one was released looks again
            async::delay_queue<string> expiries;

            ~UploadsState() {
                async::detail::QuietWakes quiet;   // a destructor's wake (rule 5 of async; DESIGN 1130)
                expiries.close();   // the sweeper's receive ends
            }
        };

        // tus's counts: digits, at most 19
        optional<uint64_t> parse_count(std::string_view v) noexcept {
            v = trim_ows(v);
            if (v.empty() || v.size() > 19) {
                return nullopt;
            }
            uint64_t n = 0;
            for (char c : v) {
                if (c < '0' || c > '9') {
                    return nullopt;
                }
                n = n * 10 + uint64_t(c - '0');
            }
            return n;
        }

        // An Item of RFC 9651 without its parameters (";..." after the bare
        // item): what Upload-Offset, Upload-Length and Upload-Complete carry
        std::string_view sf_bare_item(std::string_view v) noexcept {
            v = trim_ows(v);
            return trim_ows(v.substr(0, v.find(';')));
        }

        // A non-negative sf-integer (RFC 9651 §3.3.1: at most 15 digits);
        // any other value: nullopt, the field ignored (draft-14 §4.1.1)
        optional<uint64_t> parse_sf_count(std::string_view v) noexcept {
            v = sf_bare_item(v);
            if (v.empty() || v.size() > 15) {
                return nullopt;
            }
            return parse_count(v);
        }

        // An sf-boolean (RFC 9651 §3.3.6): ?0, ?1, its parameters ignored
        optional<bool> parse_sf_bool(std::string_view v) noexcept {
            v = sf_bare_item(v);
            if (v == "?1") {
                return true;
            }
            if (v == "?0") {
                return false;
            }
            return nullopt;
        }

        bool upload_id(std::string_view s) noexcept {
            if (s.size() != 32) {
                return false;
            }
            for (char c : s) {
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                    return false;
                }
            }
            return true;
        }

        string new_upload_id() {
            byte raw[16];
            crypto::random::fill(span<byte>(raw, 16));
            static constexpr char hex[] = "0123456789abcdef";
            char t[32];
            for (int i = 0; i < 16; ++i) {
                t[2 * i] = hex[uint8_t(raw[i]) >> 4];
                t[2 * i + 1] = hex[uint8_t(raw[i]) & 15];
            }
            return string(std::string_view(t, 32));
        }

        string info_name(const string& id) {
            return string::concat(id.as_string_view(), ".info");
        }

        // The acknowledged offset in the record: 20 digits at a fixed place
        // (a JSON string), so that an append rewrites those 20 bytes alone,
        // within the record's first sector
        inline constexpr uint64_t InfoOffsetAt = 11;   // after {"offset":"

        using OffsetDigits = array<char, 20>;

        OffsetDigits offset_digits(uint64_t n) noexcept {
            OffsetDigits d;
            for (size_t i = d.size(); i-- > 0; n /= 10) {
                d[i] = char('0' + n % 10);
            }
            return d;
        }

        optional<uint64_t> parse_offset_digits(std::string_view v) noexcept {
            if (v.size() != 20) {
                return nullopt;
            }
            uint64_t n = 0;
            for (char c : v) {
                if (c < '0' || c > '9' || n > (UINT64_MAX - uint64_t(c - '0')) / 10) {
                    return nullopt;
                }
                n = n * 10 + uint64_t(c - '0');
            }
            return n;
        }

        // An append's data on the medium, then the record's offset, in that
        // order, before the answer. A file of the disk: the data's barrier
        // (io::detail::barrier_sync: F_BARRIERFSYNC on macOS, fcntl(2): its
        // writes reach the medium before any made after it, no wait for the
        // medium), the record's 20 bytes, the record's full sync, whose
        // drive flush takes both: one flush an append, as before the record
        // (two full syncs were 25 % slower: FIX 2 in progress/c1-g4a.txt).
        // Linux documents no barrier cheaper than fdatasync. Another tree
        // (memory): each synced as it says
        expected<void, io::error> sync_data_then_offset(const io::fs_file& data, const io::fs_file& info, const OffsetDigits& d) {
            const span<const byte> digits(reinterpret_cast<const byte*>(d.data()), d.size());
            auto* disk = dynamic_cast<io::detail::DiskFsFile*>(io::detail::FsFileAccess::state(data).get());
            if (disk && info) {
                int rc = -1;
                int code = EBADF;
                (void)io::detail::FileAccess::with_fd(disk->file, [&](int fd) {
                    rc = io::detail::barrier_sync(fd);
                    code = errno;
                });
                if (rc != 0) {
                    return unexpected(io::error(std::error_code(code, std::generic_category()), string("sync"), disk->name));
                }
            } else if (auto r = data.sync(); !r) {
                return r;
            }
            if (!info) {
                return {};
            }
            if (auto w = info.write_at(digits, InfoOffsetAt); !w) {
                return unexpected(w.error());
            }
            return info.sync();
        }

        // The upload's record beside its file: the acknowledged offset, the
        // length and the metadata. A server started again takes the
        // record's offset, the file cut back to it: bytes past it were
        // never acknowledged (an append a crash cut before its answer), and
        // a file system may keep a size whose last bytes never reached it
        expected<void, io::error> write_info(const io::fs& storage, const Upload& u) {
            const OffsetDigits d = offset_digits(u.offset);
            const string text = string::concat("{\"offset\":\"", std::string_view(d.data(), d.size()), "\",\"length\":",
                                               u.length ? std::to_string(*u.length) : std::string("null"), ",\"metadata\":",
                                               encoding::json(u.metadata).to_string().as_string_view(), "}");
            return storage.write_file(info_name(u.id), as_bytes(text.as_slice()));   // the string its owner
        }

        // An upload's file and record removed; a removal that fails is let
        // go of, and a storage of the program's that throws is told to
        // on_error, the sweep, the request and the other removals going on
        // (DESIGN 1244)
        void remove_files(const UploadsState& s, const string& id) {
            for (int i = 0; i < 2; ++i) {
                try {
                    (void)s.storage.remove(i == 0 ? id : info_name(id));
                } catch (...) {
                    net::detail::tell_error(s.options.on_error, "http uploads",
                                            net::detail::thrown_text(string::concat("the storage's remove of the upload ", sgcl::detail::escape_controls(id.as_string_view())), std::current_exception()));
                }
            }
        }

        // The time an unfinished upload is kept without an append: expire,
        // or expire_empty while it has no byte (DESIGN 1002)
        duration upload_keep(const UploadsState& s, const Upload& u) noexcept {
            const duration& empty = s.options.expire_empty;
            return u.offset == 0 && !u.complete && empty > duration::zero() && empty < s.options.expire ? empty : s.options.expire;
        }

        // A client's share of the unfinished uploads given back, the lock
        // held: when the upload leaves the unfinished ones (completed,
        // released, never made)
        void client_done_locked(UploadsState& s, Upload& u) {
            if (u.client.empty()) {
                return;
            }
            if (auto it = s.clients.find(u.client); it != s.clients.end()) {
                if (--it->second == 0) {
                    s.clients.erase(it);
                }
            }
            u.client = string();
        }

        // The upload out of the table, the lock held: its count given back
        // (the unfinished or the complete one, never both, never twice),
        // marked gone so that an append still running neither moves nor
        // completes it and no new one claims it; false when it was out
        // already. Its id held until its files go: the releaser removes them
        // outside the lock (drop_released), or, when an append holds them,
        // removes the record and leaves the rest to the holder (unclaim)
        bool release_locked(UploadsState& s, const tracked_ptr<Upload>& u) {
            auto it = s.table.find(u->id);
            if (it == s.table.end() || it->second.get() != u.get()) {
                return false;
            }
            if (u->complete) {
                s.finished -= 1;
            } else {
                s.unfinished -= 1;
                client_done_locked(s, *u);
            }
            u->gone = true;
            (void)s.expiries.remove(u->expiry);
            // never taken in again from the storage (find_upload): held until
            // the record and the files are removed (a holder may write the
            // record again meanwhile), and the count of releases moved for a
            // find_upload whose read of the record this one overtook. Before
            // the erase: u may be the table's own reference (the sweeper's)
            s.held.insert(u->id);
            s.releases += 1;
            s.table.erase(it);
            return true;
        }

        // The files of released uploads that no append holds removed, then
        // their ids no longer held: outside the lock
        void drop_released(UploadsState& s, const vector<string>& ids) {
            if (ids.empty()) {
                return;
            }
            for (auto& id : ids) {
                remove_files(s, id);
            }
            std::lock_guard g(s.lock);
            for (auto& id : ids) {
                s.held.erase(id);
            }
        }

        // The complete uploads past max_uploads given up, the oldest first,
        // the lock held: out of the table, their ids in `out` (the caller
        // removes their files, outside the lock). One whose on_complete runs
        // (claimed) waits for the next time; the ids of uploads gone already
        // are dropped, and the queue compacted when they are many
        void trim_completed_locked(UploadsState& s, vector<string>& out) {
            for (size_t tries = s.completions.size(); s.finished > s.options.max_uploads && tries > 0; --tries) {
                string id = std::move(s.completions.front());
                s.completions.pop_front();
                auto it = s.table.find(id);
                if (it == s.table.end() || !it->second->complete) {
                    continue;
                }
                if (it->second->busy) {
                    s.completions.push_back(std::move(id));
                    continue;
                }
                const tracked_ptr<Upload> u = it->second;
                (void)release_locked(s, u);
                out.push_back(std::move(id));
            }
            if (s.completions.size() > 2 * s.options.max_uploads + 16) {
                deque<string> kept;
                for (auto& id : s.completions) {
                    if (auto it = s.table.find(id); it != s.table.end() && it->second->complete) {
                        kept.push_back(id);
                    }
                }
                s.completions = std::move(kept);
            }
        }

        // The upload counted with the complete ones, the lock held
        void complete_locked(UploadsState& s, Upload& u, vector<string>& evicted) {
            const bool empty = u.offset == 0;
            u.complete = true;
            u.length = u.offset;
            s.unfinished -= 1;
            client_done_locked(s, u);
            if (empty && s.options.expire_empty > duration::zero()) {
                s.expiries.reset(u.expiry, s.options.expire);   // kept as long as a whole one, no longer as an empty one
                u.expires = time::now() + s.options.expire;
            }
            s.finished += 1;
            s.completions.push_back(u.id);
            trim_completed_locked(s, evicted);
        }

        // The upload of an id: the table's, or one a server before this one
        // left in the storage (its info and its file's size), taken in
        std::pair<tracked_ptr<Upload>, bool> find_upload(UploadsState& s, const string& id) {
            uint64_t releases = 0;
            {
                std::lock_guard g(s.lock);
                if (auto it = s.table.find(id); it != s.table.end()) {
                    return {it->second, false};
                }
                if (s.held.contains(id)) {
                    return {tracked_ptr<Upload>(), false};   // released, its files not removed yet
                }
                releases = s.releases;
            }
            auto info = s.storage.read_text(info_name(id));
            auto st = s.storage.stat(id);
            if (!info || !st || !st->is_regular() || info->size() > UploadMetadataMax * 2) {
                return {tracked_ptr<Upload>(), false};
            }
            auto j = encoding::json::parse(*info);
            if (!j || !j->is_object()) {
                return {tracked_ptr<Upload>(), false};
            }
            tracked_ptr u = make_tracked<Upload>();
            u->id = id;
            if (auto n = encoding::detail::number_uint((*j)["length"])) {
                u->length = *n;
            }
            u->metadata = encoding::detail::string_or((*j)["metadata"]);
            // the record's acknowledged offset, the file cut back to it
            const optional<string> recorded = encoding::detail::string_of((*j)["offset"]);
            const optional<uint64_t> acked = recorded ? parse_offset_digits(recorded->as_string_view()) : nullopt;
            if (!acked || (u->length && *acked > *u->length)) {
                return {tracked_ptr<Upload>(), false};
            }
            u->offset = std::min<uint64_t>(*acked, st->size);
            if (u->offset < st->size) {
                if (auto f = s.storage.open_file(id, io::open_mode{.read = false, .write = true})) {
                    (void)f->set_info(io::info_change{.size = u->offset});
                    (void)f->close();
                }
            }
            // whole before the restart (the program had its on_complete):
            // kept as a complete one, within their bound
            const bool whole = u->length && u->offset == *u->length;
            vector<string> evicted;
            {
                std::lock_guard g(s.lock);
                if (auto it = s.table.find(id); it != s.table.end()) {
                    return {it->second, false};
                }
                // released while the record was read (a DELETE, an eviction),
                // or its files still a holder's: gone, not taken in again.
                // Not held now and no release since the first look: the
                // record read was no released upload's (one released before
                // that look was held until its record went, and none is
                // claimed after its release). A release since: the record
                // looked at again under the lock, a rare case
                if (s.held.contains(id) || (s.releases != releases && !s.storage.exists(info_name(id)))) {
                    return {tracked_ptr<Upload>(), false};
                }
                if (!whole && s.unfinished >= s.options.max_uploads) {
                    return {tracked_ptr<Upload>(), true};
                }
                const duration keep = whole ? s.options.expire : upload_keep(s, *u);
                u->expiry = s.expiries.insert(id, keep);
                u->expires = time::now() + keep;
                s.table.insert_or_assign(id, u);
                if (whole) {
                    u->complete = true;
                    s.finished += 1;
                    s.completions.push_back(id);
                    trim_completed_locked(s, evicted);
                } else {
                    s.unfinished += 1;
                }
            }
            drop_released(s, evicted);
            return {u, false};
        }

        // An expiry come: the upload removed, unless an append runs (then
        // its expiry later); false when the state is gone. A plain function
        // out of line, so that the store's lock, its guard and the walk of
        // the table lie in its call's frame on the stack and never in the
        // sweeper's: a build without optimization keeps every local of a
        // coroutine in its frame after its scope ends, and a sweeper that
        // kept them there held the state through them while it waited for
        // the next expiry (DESIGN 938)
        SGCL_NOINLINE bool expire_upload(const weak_ptr<UploadsState>& weak, const string& id) {
            tracked_ptr<UploadsState> s = weak.lock();
            if (!s) {
                return false;
            }
            bool remove = false;
            {
                std::lock_guard g(s->lock);
                if (auto it = s->table.find(id); it != s->table.end()) {
                    if (it->second->busy) {
                        it->second->expiry = s->expiries.insert(id, upload_keep(*s, *it->second));   // an append runs: later
                    } else {
                        remove = release_locked(*s, it->second);
                    }
                }
            }
            if (remove) {
                drop_released(*s, vector<string>{id});
            }
            return true;
        }

        // The expired uploads removed, as their times come; ends when the
        // state does (its queue closed) or is gone. The frame keeps the
        // queue, the weak pointer and the id received, nothing of the state
        async::task<> sweep_uploads(async::delay_queue<string> q, weak_ptr<UploadsState> weak) {
            for (;;) {
                optional<string> id = co_await q.receive();
                if (!id || !expire_upload(weak, *id)) {
                    co_return;
                }
            }
        }

        enum class AppendEnd : uint8_t { ok, too_large, checksum_mismatch, write_failed, read_failed, too_short };

        struct Appended {
            AppendEnd end = AppendEnd::ok;
            uint64_t written = 0;   // kept (synced)
        };

        // The request's body written at the offset as it comes, at most
        // `limit` bytes, synced; a body cut short keeps what came (none when
        // a checksum was asked: it is of the whole); a checksum that does
        // not match, or a body past the limit, keeps nothing
        async::task<Appended> append_body(tracked_ptr<UploadsState> s, string id, request r, uint64_t at, uint64_t limit, int checksum,
                                          string expected_digest, bool exact = false) {
            Appended out;
            auto& req = *RequestAccess::impl(r);
            if (!req.body) {
                co_return out;
            }
            if (req.content_length && *req.content_length > limit) {
                out.end = AppendEnd::too_large;
                co_return out;
            }
            auto f = s->storage.open_file(id, io::open_mode{.read = false, .write = true});
            if (!f) {
                out.end = AppendEnd::write_failed;
                co_return out;
            }
            // managed: a slice of it, owned, may go to the blocking pool. No
            // larger than the content can be: a short append takes a short
            // block (a 256 KiB block a request of a few bytes was the fuzz's)
            uint64_t want = std::min<uint64_t>(UploadBlock, limit + 1);
            if (req.content_length) {
                want = std::min<uint64_t>(want, *req.content_length + 1);
            }
            vector<byte> block(size_t(std::max<uint64_t>(want, 1)));
            crypto::sha1 h1;
            crypto::sha256 h256;
            io::reader body = r.body();
            uint64_t written = 0;
            bool cut = false;
            for (bool end = false; !end;) {
                // the block filled from the body's reads (they give what came,
                // often less), then written in one call: a hop to the pool a
                // block, not a read
                size_t filled = 0;
                while (filled < block.size()) {
                    auto n = co_await body.async_read(slice<byte>(block.as_slice()).subslice(filled));
                    if (!n) {
                        cut = true;
                        end = true;
                        break;
                    }
                    if (*n == 0) {
                        end = true;
                        break;
                    }
                    filled += *n;
                }
                if (filled == 0) {
                    break;
                }
                if (written + filled > limit) {
                    out.end = AppendEnd::too_large;
                    break;
                }
                const slice<const byte> part = slice<const byte>(block.as_slice()).first(filled);
                if (checksum == 1) {
                    h1.update(part);
                } else if (checksum == 2) {
                    h256.update(part);
                }
                auto w = co_await f->async_write_at(part, at + written);
                if (!w) {
                    out.end = AppendEnd::write_failed;
                    break;
                }
                written += filled;
            }
            if (out.end == AppendEnd::ok && exact && (cut || written != limit)) {
                out.end = AppendEnd::too_short;   // a completing append that does not reach the length: nothing kept
            }
            if (out.end == AppendEnd::ok && checksum) {
                if (cut) {
                    out.end = AppendEnd::read_failed;
                } else {
                    const bool same = checksum == 1 ? encoding::base64::standard.encode(h1.digest().as_span()) == expected_digest
                                                    : encoding::base64::standard.encode(h256.digest().as_span()) == expected_digest;
                    if (!same) {
                        out.end = AppendEnd::checksum_mismatch;
                    }
                }
            }
            if (out.end != AppendEnd::ok) {
                // nothing of this append kept: the file back to the offset
                // (a cut body without a checksum keeps what came, below)
                (void)f->set_info(io::info_change{.size = at});
                (void)f->close();
                co_return out;
            }
            // the data synced (F_FULLFSYNC on macOS: milliseconds), then the
            // record's offset written and synced, on the blocking pool, never
            // on a worker; unsynced: the offset written at once
            io::fs_file file = *f;
            io::fs_file info;
            if (written) {
                if (auto i = s->storage.open_file(info_name(id), io::open_mode{.read = false, .write = true})) {
                    info = *i;
                }
            }
            const OffsetDigits digits = offset_digits(at + written);
            expected<void, io::error> synced;
            if (s->options.sync) {
                synced = co_await async::spawn_blocking([file, info, digits]() { return sync_data_then_offset(file, info, digits); });
            } else if (info) {
                (void)info.write_at(span<const byte>(reinterpret_cast<const byte*>(digits.data()), digits.size()), InfoOffsetAt);
            }
            if (info) {
                (void)info.close();
            }
            if (!synced) {
                (void)f->set_info(io::info_change{.size = at});
                (void)f->close();
                out.end = AppendEnd::write_failed;
                co_return out;
            }
            if (s->options.sync) {
                upload_syncs.fetch_add(1, std::memory_order_relaxed);
            }
            (void)f->close();
            out.written = written;
            out.end = cut ? AppendEnd::read_failed : AppendEnd::ok;
            co_return out;
        }

        // What an answer tells of an upload, copied under the lock (an
        // append that ends, a HEAD, a DELETE run on other threads)
        struct UploadView {
            uint64_t offset = 0;
            optional<uint64_t> length;
            bool complete = false;
            bool gone = false;
            time::datetime expires;
        };

        UploadView view(UploadsState& s, const Upload& u) {
            std::lock_guard g(s.lock);
            return UploadView{u.offset, u.length, u.complete, u.gone, u.expires};
        }

        // Claims the upload for one append (or for its on_complete): false
        // when another runs or the upload is gone (no holder starts after
        // its release: the files are the releaser's to remove). The claim's
        // holder alone moves the offset, the length and the completeness
        // (under the lock); a DELETE of a claimed upload takes it out of the
        // table and leaves its files to the holder, removed when it lets go
        // (unclaim)
        bool claim(UploadsState& s, const tracked_ptr<Upload>& u) {
            std::lock_guard g(s.lock);
            if (u->busy || u->gone) {
                return false;
            }
            u->busy = true;
            return true;
        }

        void unclaim(UploadsState& s, const tracked_ptr<Upload>& u) {
            bool remove = false;
            {
                std::lock_guard g(s.lock);
                u->busy = false;
                remove = u->gone;
            }
            if (remove) {
                remove_files(s, u->id);
                std::lock_guard g(s.lock);
                s.held.erase(u->id);
            }
        }

        // A claim let go of on every way out of its scope, a throw of
        // on_complete's among them: the upload usable again, the files of
        // one released meanwhile removed (DESIGN 1002)
        struct ClaimGuard {
            UploadsState& s;
            const tracked_ptr<Upload>& u;

            ~ClaimGuard() {
                unclaim(s, u);
            }
        };

        // The claimed upload whole: counted with the complete ones (the
        // oldest past the bound given up), its record written, the program
        // told; nothing for one gone (a DELETE, the expiry) or complete
        // already. The claim held throughout: no DELETE and no eviction
        // removes the file before on_complete has run
        void complete_claimed(UploadsState& s, const tracked_ptr<Upload>& u) {
            vector<string> evicted;
            {
                std::lock_guard g(s.lock);
                if (u->gone || u->complete) {
                    return;
                }
                complete_locked(s, *u, evicted);
            }
            // the uploads it pushed out of the bound removed whatever
            // on_complete does: a throw goes on to the server's recovery
            struct Evicted {
                UploadsState& s;
                const vector<string>& ids;

                ~Evicted() {
                    drop_released(s, ids);
                }
            } drop{s, evicted};
            (void)write_info(s.storage, *u);
            if (s.options.on_complete) {
                s.options.on_complete(u->id, u->id, u->offset);
            }
        }

        // An append's end, the claim let go: what it kept counted, the
        // expiry moved, the upload completed when whole (tus: the offset at
        // the length; the IETF: Upload-Complete: ?1 of an append that ended
        // well); of an upload gone meanwhile (a DELETE between the body's
        // bytes) nothing moved and its files removed. What the answer tells
        UploadView end_append(UploadsState& s, const tracked_ptr<Upload>& u, uint64_t written, bool moved, bool whole_asked, bool tus) {
            bool whole = false;
            {
                std::lock_guard g(s.lock);
                if (!u->gone) {
                    u->offset += written;
                    if (moved) {
                        const duration keep = upload_keep(s, *u);
                        s.expiries.reset(u->expiry, keep);
                        u->expires = time::now() + keep;
                    }
                    whole = !u->complete && (tus ? u->length && u->offset == *u->length : whole_asked);
                }
            }
            {
                ClaimGuard held{s, u};   // let go of after on_complete, or when it throws
                if (whole) {
                    complete_claimed(s, u);
                }
            }
            return view(s, *u);
        }

        string upload_location(const UploadsState& s, const string& id) {
            return string::concat(s.options.prefix.as_string_view(), id.as_string_view());
        }

        // Upload-Limit (draft-14 §5.1): max-size, and max-age, the seconds
        // left of the upload (of a new one: expire)
        string upload_limit(const UploadsState& s, const UploadView* u) {
            int64_t age = std::max<int64_t>(s.options.expire.nanoseconds() / 1000000000, 0);
            if (u) {
                age = std::max<int64_t>(u->expires.unix_seconds() - time::now().unix_seconds(), 0);
            }
            return string::concat("max-size=", std::to_string(s.options.max_size), ", max-age=", std::to_string(age));
        }

        void ietf_fields(const UploadsState& s, response_writer& w, std::string_view version, const UploadView* u) {
            w.set_header("Upload-Draft-Interop-Version", string(version));
            w.set_header("Upload-Limit", upload_limit(s, u));
        }

        // A problem of the protocol: Upload-Complete: ?0 (the semantics of
        // the resumable upload, not of the target, §4.2.1), the offset when
        // the upload is known
        void ietf_problem(response_writer& w, int code, const char* type, const char* title, const char* detail, const UploadView* u = nullptr,
                          encoding::json ext = {}) {
            problem p;
            p.type = type ? string(type) : string("about:blank");
            if (title) {
                p.title = title;
            }
            p.detail = detail;
            p.extensions = ext;
            w.set_header("Upload-Complete", "?0");
            if (u) {
                w.set_header("Upload-Offset", string(std::to_string(u->offset)));
            }
            w.problem(code, p);
        }

        inline constexpr const char* InconsistentLength = "https://iana.org/assignments/http-problem-types#inconsistent-upload-length";
        inline constexpr const char* MismatchingOffset = "https://iana.org/assignments/http-problem-types#mismatching-upload-offset";

        // Whose share a creation counts in: the user an authentication
        // middleware let in, else the remote address (DESIGN 1002)
        string upload_client(const request& r) {
            string user = r.authenticated_user();
            if (!user.empty()) {
                return string::concat("u:", user.as_string_view());
            }
            return string::concat("a:", RequestAccess::impl(r)->remote.address().to_string().as_string_view());
        }

        // A creation refused by admit_upload or the bound of uploads
        bool admitted(UploadsState& s, const request& r, uint64_t declared, response_writer& w) {
            if (s.options.admit_upload) {
                auto d = s.options.admit_upload(r, declared);
                if (d.verdict == verdict::deny) {
                    w.error(d.code >= 400 && d.code <= 599 ? d.code : status::forbidden, d.reason.empty() ? string("upload refused") : d.reason);
                    return false;
                }
            }
            return true;
        }

        // A new upload in the table and the storage; null when the bound of
        // unfinished uploads is reached or the storage refuses
        tracked_ptr<Upload> create_upload(UploadsState& s, optional<uint64_t> length, string metadata, const string& client) {
            tracked_ptr u = make_tracked<Upload>();
            u->id = new_upload_id();
            u->length = length;
            u->metadata = std::move(metadata);
            {
                std::lock_guard g(s.lock);
                if (s.unfinished >= s.options.max_uploads) {
                    return tracked_ptr<Upload>();
                }
                // the client's share: its count found or made (a key the
                // client's own, at most one per unfinished upload)
                auto it = s.clients.find(client);
                if (it != s.clients.end() && it->second >= std::max<size_t>(s.options.max_uploads_per_client, 1)) {
                    return tracked_ptr<Upload>();
                }
                if (it == s.clients.end()) {
                    it = s.clients.insert_or_assign(client, size_t(0)).first;
                }
                it->second += 1;
                u->client = client;
                s.unfinished += 1;
            }
            auto f = s.storage.open_file(u->id, io::open_mode{.read = false, .write = true, .create = true, .exclusive = true});
            if (!f || !write_info(s.storage, *u)) {
                std::lock_guard g(s.lock);
                s.unfinished -= 1;
                client_done_locked(s, *u);
                return tracked_ptr<Upload>();
            }
            (void)f->close();
            std::lock_guard g(s.lock);
            const duration keep = upload_keep(s, *u);
            u->expiry = s.expiries.insert(u->id, keep);
            u->expires = time::now() + keep;
            s.table.insert_or_assign(u->id, u);
            return u;
        }

        // The upload cancelled (DELETE, the IETF's deactivation): out of the
        // table at once, its count given back once; its files removed now,
        // or by the append that holds it when that one ends
        void cancel_upload(UploadsState& s, const tracked_ptr<Upload>& u) {
            bool released = false;
            bool held = false;
            {
                std::lock_guard g(s.lock);
                released = release_locked(s, u);
                held = u->busy;
            }
            if (!released) {
                return;
            }
            if (held) {
                (void)s.storage.remove(info_name(u->id));   // gone for a server started on the storage now; the rest the holder's
            } else {
                drop_released(s, vector<string>{u->id});
            }
        }

        // ---- tus 1.0 ---------------------------------------------------

        // metadata: the creation's, never changed after it
        void tus_head_fields(const UploadView& u, const string& metadata, response_writer& w) {
            w.set_header("Upload-Offset", string(std::to_string(u.offset)));
            if (u.length) {
                w.set_header("Upload-Length", string(std::to_string(*u.length)));
            } else {
                w.set_header("Upload-Defer-Length", "1");
            }
            if (!metadata.empty()) {
                w.set_header("Upload-Metadata", metadata);
            }
        }

        void tus_expires(const UploadView& u, response_writer& w) {
            if (!u.complete) {
                w.headers().set_date("Upload-Expires", u.expires);
            }
        }

        // The tus checksum asked: 0 none, 1 sha1, 2 sha256, -1 an algorithm
        // not offered (md5 among them) or a malformed field
        int tus_checksum(const RequestImpl& req, string& digest) {
            auto f = HeadersAccess::find(req.fields, "upload-checksum");
            if (!f) {
                return 0;
            }
            const std::string_view v = trim_ows(*f);
            const size_t sp = v.find(' ');
            if (sp == std::string_view::npos) {
                return -1;
            }
            digest = string(trim_ows(v.substr(sp + 1)));
            const std::string_view alg = v.substr(0, sp);
            return alg == "sha1" ? 1 : alg == "sha256" ? 2 : -1;
        }

        async::task<> tus_append_answer(tracked_ptr<UploadsState> s, tracked_ptr<Upload> u, request r, response_writer w, int checksum, string digest,
                                        int created) {
            // the claim held: the offset and the length are this append's
            const uint64_t limit = (u->length ? *u->length : s->options.max_size) - u->offset;
            Appended a = co_await append_body(s, u->id, r, u->offset, limit, checksum, digest);
            const UploadView v = end_append(*s, u, a.written, a.end == AppendEnd::ok || a.end == AppendEnd::read_failed, false, true);
            w.set_header("Tus-Resumable", string(TusVersion));
            if (v.gone && !v.complete) {
                w.error(status::not_found, "the upload was deleted");
                co_return;
            }
            switch (a.end) {
                case AppendEnd::too_large:
                    w.error(status::content_too_large);
                    co_return;
                case AppendEnd::checksum_mismatch:
                    w.error(460, "Checksum Mismatch");
                    co_return;
                case AppendEnd::write_failed:
                    w.error(status::internal_server_error);
                    co_return;
                case AppendEnd::read_failed:
                case AppendEnd::ok:
                case AppendEnd::too_short:
                    break;
            }
            w.set_header("Upload-Offset", string(std::to_string(v.offset)));
            tus_expires(v, w);
            if (created) {
                w.set_header("Location", upload_location(*s, u->id));
                w.set_status(status::created);
            } else {
                w.set_status(status::no_content);
            }
        }

        optional<async::task<>> tus_request(tracked_ptr<UploadsState> s, request& r, response_writer& w, std::string_view method, std::string_view rel) {
            auto& req = *RequestAccess::impl(r);
            w.set_header("Tus-Resumable", string(TusVersion));
            if (method == "OPTIONS") {
                w.set_header("Tus-Version", string(TusVersion));
                w.set_header("Tus-Extension", "creation,creation-with-upload,termination,checksum,expiration,creation-defer-length");
                w.set_header("Tus-Max-Size", string(std::to_string(s->options.max_size)));
                w.set_header("Tus-Checksum-Algorithm", "sha1,sha256");
                if (s->options.ietf) {
                    w.set_header("Upload-Limit", upload_limit(*s, nullptr));   // draft-14 §5.2: resumable uploads offered
                }
                w.set_status(status::no_content);
                return nullopt;
            }
            const auto version = HeadersAccess::find(req.fields, "tus-resumable");
            if (!version || trim_ows(*version) != TusVersion) {
                w.set_header("Tus-Version", string(TusVersion));
                w.error(status::precondition_failed, "Tus-Resumable 1.0.0 is required");
                return nullopt;
            }
            if (rel.empty()) {
                if (method != "POST") {
                    w.set_header("Allow", "POST, OPTIONS");
                    w.error(status::method_not_allowed);
                    return nullopt;
                }
                const auto len = HeadersAccess::find(req.fields, "upload-length");
                const auto defer = HeadersAccess::find(req.fields, "upload-defer-length");
                optional<uint64_t> length;
                if (len && !defer) {
                    length = parse_count(*len);
                    if (!length) {
                        w.error(status::bad_request, "Upload-Length is no count");
                        return nullopt;
                    }
                } else if (!(defer && !len && trim_ows(*defer) == "1")) {
                    w.error(status::bad_request, "Upload-Length or Upload-Defer-Length: 1 is required");
                    return nullopt;
                }
                if (length && *length > s->options.max_size) {
                    w.error(status::content_too_large);
                    return nullopt;
                }
                const string metadata = string(HeadersAccess::find(req.fields, "upload-metadata").value_or(std::string_view()));
                if (metadata.size() > UploadMetadataMax) {
                    w.error(status::bad_request, "Upload-Metadata is past 4 KiB");
                    return nullopt;
                }
                if (!admitted(*s, r, length.value_or(0), w)) {
                    return nullopt;
                }
                tracked_ptr u = create_upload(*s, length, metadata, upload_client(r));
                if (!u) {
                    w.set_header("Retry-After", "60");
                    w.error(status::service_unavailable, "too many unfinished uploads");
                    return nullopt;
                }
                (void)claim(*s, u);   // new: none holds it
                if (length && *length == 0) {
                    try {
                        complete_claimed(*s, u);
                    } catch (...) {
                        unclaim(*s, u);   // on_complete threw: the upload usable, the throw to the server's recovery (DESIGN 1002)
                        throw;
                    }
                }
                const auto ctype = HeadersAccess::find(req.fields, "content-type");
                if (req.body && ctype && iequal(trim_ows(*ctype), "application/offset+octet-stream")) {
                    return tus_append_answer(s, u, r, w, 0, string(), 1);
                }
                unclaim(*s, u);
                w.set_header("Location", upload_location(*s, u->id));
                tus_expires(view(*s, *u), w);
                w.set_status(status::created);
                return nullopt;
            }
            auto [u, full] = find_upload(*s, string(rel));
            if (!u) {
                w.error(full ? status::service_unavailable : status::not_found);
                return nullopt;
            }
            if (method == "HEAD") {
                const UploadView v = view(*s, *u);
                tus_head_fields(v, u->metadata, w);
                tus_expires(v, w);
                w.set_header("Cache-Control", "no-store");
                w.set_status(status::ok);
                return nullopt;
            }
            if (method == "DELETE") {
                cancel_upload(*s, u);
                w.set_status(status::no_content);
                return nullopt;
            }
            if (method != "PATCH") {
                w.set_header("Allow", "HEAD, PATCH, DELETE, OPTIONS");
                w.error(status::method_not_allowed);
                return nullopt;
            }
            const auto ctype = HeadersAccess::find(req.fields, "content-type");
            if (!ctype || !iequal(trim_ows(*ctype), "application/offset+octet-stream")) {
                w.error(status::unsupported_media_type);
                return nullopt;
            }
            const auto off = HeadersAccess::find(req.fields, "upload-offset");
            const optional<uint64_t> offset = off ? parse_count(*off) : nullopt;
            if (!offset) {
                w.error(status::bad_request, "Upload-Offset is required");
                return nullopt;
            }
            string digest;
            const int checksum = tus_checksum(req, digest);
            if (checksum < 0) {
                w.error(status::bad_request, "the checksum algorithms are sha1 and sha256");
                return nullopt;
            }
            if (!claim(*s, u)) {
                if (view(*s, *u).gone) {
                    w.error(status::not_found, "the upload was deleted");
                } else {
                    w.error(status::conflict, "another append of this upload runs");
                }
                return nullopt;
            }
            auto release = [&] {
                unclaim(*s, u);
            };
            if (*offset != u->offset) {
                release();
                w.error(status::conflict, "Upload-Offset is not the upload's");
                return nullopt;
            }
            if (auto len = HeadersAccess::find(req.fields, "upload-length")) {
                const optional<uint64_t> n = parse_count(*len);
                if (!n || (u->length && *u->length != *n) || *n < u->offset || *n > s->options.max_size) {
                    release();
                    w.error(status::bad_request, "Upload-Length cannot change");
                    return nullopt;
                }
                if (!u->length) {
                    {
                        std::lock_guard g(s->lock);
                        u->length = *n;
                    }
                    (void)write_info(s->storage, *u);
                }
            }
            if (u->complete) {
                release();
                w.error(status::bad_request, "the upload is complete");
                return nullopt;
            }
            return tus_append_answer(s, u, r, w, checksum, digest, 0);
        }

        // ---- IETF: draft-14 (interop 10) and interop 6 -------------------

        async::task<> ietf_append_answer(tracked_ptr<UploadsState> s, tracked_ptr<Upload> u, request r, response_writer w, bool complete,
                                         bool created, string version) {
            // the claim held: the offset and the length are this append's; a
            // completing append of a known length must reach it exactly
            const uint64_t limit = (u->length ? *u->length : s->options.max_size) - u->offset;
            const bool known = u->length.has_value();
            Appended a = co_await append_body(s, u->id, r, u->offset, limit, 0, string(), complete && known);
            const UploadView v = end_append(*s, u, a.written, a.end == AppendEnd::ok || a.end == AppendEnd::read_failed, complete && a.end == AppendEnd::ok,
                                            false);
            ietf_fields(*s, w, version.as_string_view(), &v);
            if (v.gone && !v.complete) {
                ietf_problem(w, status::not_found, nullptr, nullptr, "the upload was deleted");
                co_return;
            }
            switch (a.end) {
                case AppendEnd::too_short:
                    ietf_problem(w, status::bad_request, InconsistentLength, "inconsistent length values for upload",
                                 "the upload is complete before its length", &v);
                    co_return;
                case AppendEnd::too_large:
                    if (known) {
                        // past the representation's length: the request
                        // refused, the upload deactivated (§8.2)
                        cancel_upload(*s, u);
                        ietf_problem(w, status::bad_request, InconsistentLength, "inconsistent length values for upload",
                                     "the content goes past the representation's length: the upload is gone");
                    } else {
                        ietf_problem(w, status::content_too_large, nullptr, nullptr, "past the server's max-size", &v);
                    }
                    co_return;
                case AppendEnd::write_failed:
                    w.set_header("Upload-Complete", "?0");
                    w.error(status::internal_server_error);
                    co_return;
                case AppendEnd::read_failed:
                    // what came is kept, but no 2xx: a 2xx says the whole
                    // content was taken (§4.1.1)
                    ietf_problem(w, status::bad_request, nullptr, nullptr, "the content ended before it was whole: append from Upload-Offset", &v);
                    co_return;
                case AppendEnd::checksum_mismatch:
                case AppendEnd::ok:
                    break;
            }
            w.set_header("Upload-Offset", string(std::to_string(v.offset)));
            w.set_header("Upload-Complete", v.complete ? "?1" : "?0");
            if (created) {
                w.set_header("Location", upload_location(*s, u->id));
                w.set_status(status::created);
            } else {
                w.set_status(status::no_content);
            }
        }

        async::task<> ietf_create(tracked_ptr<UploadsState> s, tracked_ptr<Upload> u, request r, response_writer w, bool complete, string version) {
            // 104 Upload Resumption Supported (§6.2, Appendix B): the client
            // knows where to resume before it sends the content
            http::headers h;
            h.set("Location", upload_location(*s, u->id));
            h.set("Upload-Draft-Interop-Version", version);
            const UploadView v = view(*s, *u);
            h.set("Upload-Limit", upload_limit(*s, &v));
            (void)co_await w.async_send_informational(104, h);
            co_await ietf_append_answer(s, u, r, w, complete, true, std::move(version));
        }

        optional<async::task<>> ietf_request(tracked_ptr<UploadsState> s, request& r, response_writer& w, std::string_view method, std::string_view rel) {
            auto& req = *RequestAccess::impl(r);
            const std::string_view asked = sf_bare_item(*HeadersAccess::find(req.fields, "upload-draft-interop-version"));
            if (asked != InteropVersion && asked != InteropVersionTusd) {
                // no 104 to another version (Appendix B)
                ietf_problem(w, status::bad_request, nullptr, nullptr, "the interop versions of this server are 10 and 6");
                return nullopt;
            }
            const string version(asked);
            const auto c = HeadersAccess::find(req.fields, "upload-complete");
            const optional<bool> complete = c ? parse_sf_bool(*c) : nullopt;
            // Upload-Length: a value that is no sf-integer is ignored (§4.3.1)
            const auto l = HeadersAccess::find(req.fields, "upload-length");
            optional<uint64_t> declared = l ? parse_sf_count(*l) : nullopt;
            if (rel.empty()) {
                if (method == "OPTIONS") {
                    ietf_fields(*s, w, version.as_string_view(), nullptr);
                    w.set_status(status::no_content);
                    return nullopt;
                }
                if (method != "POST" && method != "PUT" && method != "PATCH") {
                    w.set_header("Allow", "POST, PUT, PATCH, OPTIONS");
                    w.error(status::method_not_allowed);
                    return nullopt;
                }
                if (!complete) {
                    ietf_fields(*s, w, version.as_string_view(), nullptr);
                    ietf_problem(w, status::bad_request, nullptr, nullptr, "Upload-Complete (?0 or ?1) is required");
                    return nullopt;
                }
                optional<uint64_t> length = declared;
                if (*complete && req.content_length) {
                    if (length && *length != *req.content_length) {
                        ietf_problem(w, status::bad_request, InconsistentLength, "inconsistent length values for upload",
                                     "Upload-Length is not the content's length");
                        return nullopt;
                    }
                    length = *req.content_length;
                }
                if ((length && *length > s->options.max_size) || (req.content_length && *req.content_length > s->options.max_size)) {
                    ietf_fields(*s, w, version.as_string_view(), nullptr);
                    ietf_problem(w, status::content_too_large, nullptr, nullptr, "past the server's max-size");
                    return nullopt;
                }
                if (length && req.content_length && *req.content_length > *length) {
                    ietf_problem(w, status::bad_request, InconsistentLength, "inconsistent length values for upload",
                                 "the content is longer than Upload-Length");
                    return nullopt;
                }
                if (!admitted(*s, r, length.value_or(0), w)) {
                    return nullopt;
                }
                tracked_ptr u = create_upload(*s, length, string(), upload_client(r));
                if (!u) {
                    w.set_header("Retry-After", "60");
                    w.error(status::service_unavailable, "too many unfinished uploads");
                    return nullopt;
                }
                claim(*s, u);
                return ietf_create(s, u, r, w, *complete, version);
            }
            auto [u, full] = find_upload(*s, string(rel));
            if (!u) {
                w.error(full ? status::service_unavailable : status::not_found);
                return nullopt;
            }
            const UploadView v0 = view(*s, *u);
            if (method == "HEAD" || method == "GET") {
                // offset retrieval (§7.2): a GET answered as a HEAD, no content
                ietf_fields(*s, w, version.as_string_view(), &v0);
                w.set_header("Upload-Offset", string(std::to_string(v0.offset)));
                w.set_header("Upload-Complete", v0.complete ? "?1" : "?0");
                if (v0.length) {
                    w.set_header("Upload-Length", string(std::to_string(*v0.length)));
                }
                w.set_header("Cache-Control", "no-store");
                w.set_status(status::no_content);
                return nullopt;
            }
            if (method == "DELETE") {
                cancel_upload(*s, u);
                w.set_status(status::no_content);
                return nullopt;
            }
            if (method != "PATCH") {
                w.set_header("Allow", "HEAD, GET, PATCH, DELETE");
                w.error(status::method_not_allowed);
                return nullopt;
            }
            ietf_fields(*s, w, version.as_string_view(), &v0);
            const auto ctype = HeadersAccess::find(req.fields, "content-type");
            if (!ctype || !iequal(trim_ows(ctype->substr(0, ctype->find(';'))), "application/partial-upload")) {
                ietf_problem(w, status::unsupported_media_type, nullptr, nullptr, "an append is application/partial-upload", &v0);
                return nullopt;
            }
            const auto off = HeadersAccess::find(req.fields, "upload-offset");
            const optional<uint64_t> offset = off ? parse_sf_count(*off) : nullopt;
            if (!offset || !complete) {
                ietf_problem(w, status::bad_request, nullptr, nullptr, "Upload-Offset and Upload-Complete are required", &v0);
                return nullopt;
            }
            if (!claim(*s, u)) {
                if (view(*s, *u).gone) {
                    ietf_problem(w, status::not_found, nullptr, nullptr, "the upload was deleted");
                } else {
                    ietf_problem(w, status::conflict, nullptr, nullptr, "another append of this upload runs", &v0);
                }
                return nullopt;
            }
            // claimed: this request alone moves the upload now
            const UploadView v = view(*s, *u);
            auto release = [&] {
                unclaim(*s, u);
            };
            if (u->complete) {
                release();
                if (*offset == v.offset && *complete && (!req.body || req.content_length.value_or(1) == 0)) {
                    // the completing append again (its answer lost): the
                    // final response replayed (§8.2)
                    w.set_header("Upload-Offset", string(std::to_string(v.offset)));
                    w.set_header("Upload-Complete", "?1");
                    w.set_status(status::no_content);
                    return nullopt;
                }
                ietf_problem(w, status::bad_request, nullptr, nullptr, "the upload is complete", &v);
                return nullopt;
            }
            if (*offset != u->offset) {
                release();
                encoding::json::builder ext;
                ext.set("expected-offset", v.offset);   // the view: after release() another append may hold it
                ext.set("provided-offset", *offset);
                ietf_problem(w, status::conflict, MismatchingOffset, "offset from request does not match offset of resource",
                             "Upload-Offset is not the upload's", &v, ext.build());
                return nullopt;
            }
            // past a known length (whatever else the fields say): refused, the
            // upload deactivated (§8.2), before the other checks of the length
            if (u->length && req.content_length && u->offset + *req.content_length > *u->length) {
                release();
                cancel_upload(*s, u);
                ietf_problem(w, status::bad_request, InconsistentLength, "inconsistent length values for upload",
                             "the content goes past the representation's length: the upload is gone");
                return nullopt;
            }
            // the representation's length: recorded once, kept consistent
            // (§4.3); Upload-Complete: ?1 makes it offset + the content
            optional<uint64_t> length = declared;
            if (*complete && req.content_length) {
                const uint64_t total = u->offset + *req.content_length;
                if (length && *length != total) {
                    release();
                    ietf_problem(w, status::bad_request, InconsistentLength, "inconsistent length values for upload",
                                 "Upload-Length is not the offset and the content's length", &v);
                    return nullopt;
                }
                length = total;
            }
            if (length) {
                if ((u->length && *u->length != *length) || *length < u->offset || *length > s->options.max_size) {
                    release();
                    ietf_problem(w, status::bad_request, InconsistentLength, "inconsistent length values for upload",
                                 "the representation's length changed", &v);
                    return nullopt;
                }
                if (!u->length) {
                    {
                        std::lock_guard g(s->lock);
                        u->length = *length;
                    }
                    (void)write_info(s->storage, *u);
                }
            }
            return ietf_append_answer(s, u, r, w, *complete, false, version);
        }

        optional<async::task<>> upload_request(tracked_ptr<UploadsState> s, request& r, response_writer& w) {
            auto& req = *RequestAccess::impl(r);
            const string path = r.url().path();
            const std::string_view prefix = s->options.prefix.as_string_view();
            std::string_view p = path.as_string_view();
            // the prefix with or without its last slash is the collection
            std::string_view rel;
            if (p.starts_with(prefix)) {
                rel = p.substr(prefix.size());
            } else if (!prefix.empty() && prefix.back() == '/' && p == prefix.substr(0, prefix.size() - 1)) {
                rel = {};
            } else {
                w.error(status::not_found);
                return nullopt;
            }
            if (!rel.empty() && !upload_id(rel)) {
                w.error(status::not_found);
                return nullopt;
            }
            std::string_view method = req.method.as_string_view();
            const bool ietf = s->options.ietf && HeadersAccess::count(req.fields, "upload-draft-interop-version");
            if (ietf) {
                return ietf_request(s, r, w, method, rel);
            }
            if (!s->options.tus) {
                w.error(status::bad_request, "this server speaks the IETF's resumable uploads (Upload-Draft-Interop-Version: 10 or 6)");
                return nullopt;
            }
            // tus: a method the client's environment cannot send, overridden
            if (auto o = HeadersAccess::find(req.fields, "x-http-method-override")) {
                const std::string_view m = trim_ows(*o);
                if (m == "PATCH" || m == "DELETE" || m == "HEAD") {
                    method = m;
                }
            }
            return tus_request(s, r, w, method, rel);
        }
    }

    uploads::uploads(const io::fs& storage, const upload_options& o)
    : _s(make_tracked<detail::UploadsState>()) {
        if (!storage) {
            throw std::invalid_argument("sgcl::net::http::uploads: an empty fs");
        }
        _s->storage = storage;
        _s->options = o;
        async::go(detail::sweep_uploads(_s->expiries, weak_ptr<detail::UploadsState>(_s)));
    }

    handler uploads::serve() const {
        detail::Step step = [s = _s](request& r, response_writer& w) -> optional<async::task<>> {
            return detail::upload_request(s, r, w);
        };
        return detail::HandlerAccess::make(std::move(step));
    }

    size_t uploads::unfinished() const noexcept {
        std::lock_guard g(_s->lock);
        return _s->unfinished;
    }
}
