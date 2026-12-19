//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/audit.h (DESIGN 625): a log whose lines are chained
// by SHA-256 and signed at checkpoints with Ed25519, written and verified.
// The audit fields have one shape, which both sides read as a suffix of the
// line: `,"audit_seq":N,"audit_prev":"<43 base64url>"` and, on a checkpoint,
// `,"audit_sig":"<86 base64url>"`, before the final '}'; no JSON tree is
// built of a line, so a file from anywhere costs a scan.
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/writer.h>
#include <sgcl/slog/audit.h>
#include <sgcl/async/blocking.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/core/clock.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/path.h>
#include <sgcl/slog/detail/text.h>
#include <sgcl/time/datetime.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::slog::detail {
    std::atomic<bool> audit_refuse_cut{false};
    std::atomic<uint64_t> audit_keys_let_go{0};

    namespace {
        constexpr size_t MaxLine = size_t(1) << 20;
        constexpr size_t HashText = 43;   // 32 bytes in base64url without padding
        constexpr size_t SigText = 86;    // 64 bytes
        constexpr std::string_view SeqKey = "\"audit_seq\":";
        constexpr std::string_view PrevKey = ",\"audit_prev\":\"";
        constexpr std::string_view SigKey = "\",\"audit_sig\":\"";
        constexpr std::string_view ContinueHead = ",\"msg\":\"audit continue\",\"audit_file\":\"";

        // base64url without padding (RFC 4648 §5), into out
        size_t b64url(const unsigned char* p, size_t n, char* out) noexcept {
            static constexpr char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
            size_t k = 0;
            size_t i = 0;
            for (; i + 3 <= n; i += 3) {
                const uint32_t v = uint32_t(p[i]) << 16 | uint32_t(p[i + 1]) << 8 | p[i + 2];
                out[k++] = A[v >> 18];
                out[k++] = A[(v >> 12) & 63];
                out[k++] = A[(v >> 6) & 63];
                out[k++] = A[v & 63];
            }
            if (n - i == 1) {
                const uint32_t v = uint32_t(p[i]) << 16;
                out[k++] = A[v >> 18];
                out[k++] = A[(v >> 12) & 63];
            } else if (n - i == 2) {
                const uint32_t v = uint32_t(p[i]) << 16 | uint32_t(p[i + 1]) << 8;
                out[k++] = A[v >> 18];
                out[k++] = A[(v >> 12) & 63];
                out[k++] = A[(v >> 6) & 63];
            }
            return k;
        }

        int b64value(char c) noexcept {
            if (c >= 'A' && c <= 'Z') {
                return c - 'A';
            }
            if (c >= 'a' && c <= 'z') {
                return c - 'a' + 26;
            }
            if (c >= '0' && c <= '9') {
                return c - '0' + 52;
            }
            return c == '-' ? 62 : c == '_' ? 63 : -1;
        }

        // base64url of 86 characters back to 64 bytes; false for one that is none
        bool unb64_sig(std::string_view t, unsigned char (&out)[64]) noexcept {
            if (t.size() != SigText) {
                return false;
            }
            size_t k = 0;
            uint32_t acc = 0;
            int bits = 0;
            for (char c : t) {
                const int v = b64value(c);
                if (v < 0) {
                    return false;
                }
                acc = acc << 6 | uint32_t(v);
                bits += 6;
                if (bits >= 8) {
                    bits -= 8;
                    if (k < 64) {
                        out[k++] = (unsigned char)(acc >> bits);
                    }
                    acc &= (1u << bits) - 1;
                }
            }
            return k == 64 && acc == 0;   // the last character's spare bits zero (one text a signature)
        }

        // The SHA-256 of a line, as its base64url text
        void line_hash(const char* p, size_t n, char (&out)[HashText]) noexcept {
            crypto::sha256 h;
            h.update(string_view(p, n));
            auto d = h.digest();
            b64url(reinterpret_cast<const unsigned char*>(d.data()), d.size(), out);
        }

        // What a checkpoint's signature covers
        std::string signed_text(uint64_t seq, std::string_view prev) {
            std::string m = "sgcl-audit-v1\n";
            m += std::to_string(seq);
            m += '\n';
            m.append(prev);
            return m;
        }

        // The audit fields of a line, read from its end
        struct Fields {
            uint64_t seq = 0;
            std::string_view prev;
            std::string_view sig;    // empty: not a checkpoint
            std::string_view file;   // an "audit continue" line's previous file (escaped as written), else empty
            bool cont = false;
        };

        // The suffix read: false (and why) for a line that is no audit line
        bool parse(std::string_view line, Fields& f, const char*& why) noexcept {
            if (line.size() < 2 || line.front() != '{' || line.back() != '}') {
                why = "is not a JSON object";
                return false;
            }
            const size_t at = line.rfind(SeqKey);
            if (at == std::string_view::npos || at == 0 || (line[at - 1] != ',' && line[at - 1] != '{')) {
                why = "has no audit_seq";
                return false;
            }
            size_t k = at + SeqKey.size();
            const size_t digits = k;
            while (k < line.size() && line[k] >= '0' && line[k] <= '9') {
                ++k;
            }
            if (k == digits || k - digits > 20 || (line[digits] == '0' && k - digits > 1)) {
                why = "has no audit_seq number";
                return false;
            }
            auto [end, ec] = std::from_chars(line.data() + digits, line.data() + k, f.seq);
            if (ec != std::errc() || end != line.data() + k) {
                why = "has an audit_seq past 64 bits";
                return false;
            }
            if (line.substr(k, PrevKey.size()) != PrevKey) {
                why = "has no audit_prev";
                return false;
            }
            k += PrevKey.size();
            if (line.size() < k + HashText + 2) {
                why = "has an audit_prev cut short";
                return false;
            }
            f.prev = line.substr(k, HashText);
            k += HashText;
            const std::string_view rest = line.substr(k);
            if (rest == "\"}") {
                f.sig = {};
            } else if (rest.size() == SigKey.size() + SigText + 2 && rest.substr(0, SigKey.size()) == SigKey && rest.substr(SigKey.size() + SigText) == "\"}") {
                f.sig = rest.substr(SigKey.size(), SigText);
            } else {
                why = "has something after its audit fields";
                return false;
            }
            const size_t c = line.find(ContinueHead);
            if (c != std::string_view::npos && c < at) {
                // the name: from after the head to the `",` before the sequence key
                const size_t name = c + ContinueHead.size();
                if (at >= name + 2 && line[at - 1] == ',' && line[at - 2] == '"') {
                    f.file = line.substr(name, at - 2 - name);
                    f.cont = true;
                }
            }
            return true;
        }

        // A name as a JSON string's content (slog's escaping)
        std::string json_text(std::string_view s) {
            Buf b;
            json_string(b, s.data(), s.size());
            std::string_view v = b.view();
            return std::string(v.substr(1, v.size() - 2));
        }

        std::string time_now() {
            char t[TimeTextSize];
            const size_t n = time_json(t, time::detail::now_nanos(), 0);
            return std::string(t, n);
        }

        // path.<sequence, 20 digits>: a rotated file, its last line's sequence
        std::string rotated_name(const std::string& path, uint64_t seq) {
            char digits[24];
            std::snprintf(digits, sizeof digits, "%020llu", (unsigned long long)seq);
            return path + "." + digits;
        }
    }

    struct AuditState {
        // The stream's primitives on the state, what a value made of the
        // handle calls: the handle's forms over this state
        expected<size_t, io::error> write(span<const byte> data);
        expected<void, io::error> close();

        std::mutex lock;
        std::string path;   // plain: a name (the file's path) (DESIGN 886)
        audit_options o;
        std::unique_ptr<crypto::ed25519::private_key> key;   // plain memory, never managed
        io::file file;
        uint64_t size = 0;            // the current file's bytes
        uint64_t seq = 0;             // the last line's
        char prev[HashText] = {};     // the last line's hash (the empty text's before the first)
        bool last_is_checkpoint = false;
        uint64_t since = 0;           // records since the last checkpoint
        time_point last_checkpoint;
        // A line not ended yet (at most MaxLine, 1 MiB) and the lines of one
        // write, written as one: counted plain memory (RULES 3.6 e), so that
        // a file let go of unclosed is counted by the collector's trigger
        // and goes with its sweep; each given back past BufferKeep (64 KiB)
        // where a line ends and where a write's lines are written
        // (clear_buffer), and whole when the work ends: close(), or the file
        // left failed (let_go_of_buffers) (SlogAudit_Tests.
        // AFileLetGoOfMidLineIsCounted, AClosedFileHoldsNoBuffer,
        // AFailedFileHoldsNoBuffer; DESIGN 1419)
        sgcl::detail::CountedString pending;   // a line not ended yet
        sgcl::detail::CountedString out;       // the lines of a write, written as one
        bool closed = false;
        optional<io::error> failed;   // a write the file could not be cut back after: every later call returns it

        // What the file holds: the chain's state after the last line that
        // reached it (set by open and by every flush that went through), so
        // that a failed or short write is undone, not chained onto
        struct Kept {
            uint64_t size = 0;
            uint64_t seq = 0;
            char prev[HashText] = {};
            bool last_is_checkpoint = false;
            uint64_t since = 0;
            time_point last_checkpoint;
        } kept;

        void keep() noexcept {
            kept.size = size;
            kept.seq = seq;
            std::memcpy(kept.prev, prev, HashText);
            kept.last_is_checkpoint = last_is_checkpoint;
            kept.since = since;
            kept.last_checkpoint = last_checkpoint;
        }

        // A write that failed or went short: the file cut back to its last
        // whole line and the chain's state to it, the error returned; a
        // cut that fails leaves the file failed (the bytes of a part line
        // stay in it: verify_audit reports them as tail_cut)
        unexpected<io::error> undo(io::error e) {
            auto t = audit_refuse_cut.load(std::memory_order_relaxed) ? expected<void, io::error>(unexpected(e)) : file.truncate(kept.size);
            size = kept.size;
            seq = kept.seq;
            std::memcpy(prev, kept.prev, HashText);
            last_is_checkpoint = kept.last_is_checkpoint;
            since = kept.since;
            last_checkpoint = kept.last_checkpoint;
            sgcl::detail::clear_buffer(out);
            if (!t) {
                failed = e;
            }
            return unexpected(std::move(e));
        }

        io::error fail(std::errc e, const char* what) const {
            return io::error(std::make_error_code(e), "audit", string(path + ": " + what));
        }

        // The private key let go of (its bytes zeroed by its destructor)
        // when the work ends: at close() and at a refused open, never left
        // to the sweep (RULES 3.17)
        void let_go_of_key() noexcept {
            if (key) {
                key.reset();
                audit_keys_let_go.fetch_add(1, std::memory_order_relaxed);
            }
        }

        // The two buffers given back: the work has ended (close(), or the
        // file left failed, after which every call returns the failure)
        void let_go_of_buffers() noexcept {
            sgcl::detail::CountedString().swap(pending);
            sgcl::detail::CountedString().swap(out);
        }

        // The batch written to the file
        expected<void, io::error> flush() {
            if (out.empty()) {
                return {};
            }
            auto w = file.write(string_view(out));
            if (!w) {
                return undo(io::error(w.error().code(), "audit", string(path)));
            }
            size += out.size();
            sgcl::detail::clear_buffer(out);
            keep();
            return {};
        }

        // One line of the chain, its fields appended (`body`: the line
        // without its closing brace, `comma`: whether a field is before)
        void chain(std::string_view body, bool comma, std::string_view sig = {}) {
            ++seq;
            const size_t start = out.size();
            out.append(body);
            if (comma) {
                out += ',';
            }
            out.append(SeqKey);
            out += std::to_string(seq);
            out.append(PrevKey);
            out.append(prev, HashText);
            if (!sig.empty()) {
                out.append(SigKey);
                out.append(sig);
            }
            out += "\"}";
            line_hash(out.data() + start, out.size() - start, prev);
            out += '\n';
            last_is_checkpoint = !sig.empty();
        }

        void checkpoint_line() {
            const std::string msg = signed_text(seq + 1, std::string_view(prev, HashText));
            auto s = key->sign(span<const byte>(reinterpret_cast<const byte*>(msg.data()), msg.size()));
            char sig[SigText];
            // rules-lint: ok K6: the checkpoint's signature, public
            b64url(reinterpret_cast<const unsigned char*>(s.data()), s.size(), sig);
            const std::string body = "{\"time\":\"" + time_now() + "\",\"level\":\"INFO\",\"msg\":\"audit checkpoint\"";
            chain(body, true, std::string_view(sig, SigText));
            since = 0;
            last_checkpoint = clock::now();
        }

        expected<void, io::error> checkpoint_now() {
            checkpoint_line();
            if (auto f = flush(); !f) {
                return f;
            }
            if (o.sync) {
                if (auto s = file.sync(); !s) {
                    return unexpected(io::error(s.error().code(), "audit", string(path)));
                }
            }
            return {};
        }

        // The file rotated: a checkpoint into it, renamed, a new one at the
        // path begun with the line that names it
        expected<void, io::error> rotate() {
            if (auto c = checkpoint_now(); !c) {
                return c;
            }
            const std::string old = rotated_name(path, seq);
            (void)file.close();
            if (auto r = io::rename(string(path), string(old)); !r) {
                // the file goes on at its path (it rotates at a later line)
                auto again = io::open(string(path), io::open_flags::write | io::open_flags::append);
                if (again) {
                    file = *again;
                } else {
                    failed = again.error();
                }
                return unexpected(r.error());
            }
            auto f = io::open(string(path), io::open_flags::write | io::open_flags::create | io::open_flags::append);
            if (!f) {
                failed = f.error();   // the chain is in the renamed file, the path has none: nothing to go on with
                return unexpected(f.error());
            }
            file = *f;
            size = 0;
            keep();
            const std::string body = "{\"time\":\"" + time_now() + "\",\"level\":\"INFO\"" + std::string(ContinueHead) + json_text(io::path::base(string(old)).as_string_view()) + "\"";
            chain(body, true);
            if (auto w = flush(); !w) {
                failed = w.error();   // a new file without its continue line would not verify as the chain's next
                return w;
            }
            remove_old();
            return {};
        }

        // The rotated files past rotation.keep removed, the oldest first
        void remove_old() {
            if (o.rotation.keep == 0) {
                return;
            }
            const string dir = io::path::dir(string(path));
            const std::string base(io::path::base(string(path)).as_string_view());
            auto entries = io::read_dir(dir.empty() ? string(".") : dir);
            if (!entries) {
                return;
            }
            std::vector<std::string> rotated;
            for (const auto& e : *entries) {
                const std::string_view n = e.name.as_string_view();
                if (n.size() == base.size() + 21 && n.substr(0, base.size()) == base && n[base.size()] == '.' &&
                    std::all_of(n.begin() + std::ptrdiff_t(base.size() + 1), n.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                    rotated.emplace_back(n);
                }
            }
            std::sort(rotated.begin(), rotated.end());
            while (rotated.size() > o.rotation.keep) {
                (void)io::remove(io::path::join(dir.empty() ? string(".") : dir, string(rotated.front())));
                rotated.erase(rotated.begin());
            }
        }

        // One complete line of the program's (no '\n')
        expected<void, io::error> line(std::string_view l) {
            while (!l.empty() && (l.back() == '\r' || l.back() == ' ' || l.back() == '\t')) {
                l.remove_suffix(1);
            }
            if (l.empty()) {
                return {};
            }
            if (l.size() < 2 || l.front() != '{' || l.back() != '}') {
                return unexpected(fail(std::errc::invalid_argument, "a line that is no JSON object"));
            }
            std::string_view body = l.substr(0, l.size() - 1);
            size_t k = body.size();
            while (k > 0 && (body[k - 1] == ' ' || body[k - 1] == '\t')) {
                --k;
            }
            const bool comma = k > 0 && body[k - 1] != '{';
            body = body.substr(0, k);
            const uint64_t room = body.size() + 32 + HashText + 24;
            if (o.rotation.max_size && size + out.size() > 0 && size + out.size() + room > o.rotation.max_size) {
                if (auto f = flush(); !f) {
                    return f;
                }
                if (auto r = rotate(); !r) {
                    return r;
                }
            }
            chain(body, comma);
            ++since;
            const bool by_count = o.checkpoint_every && since >= o.checkpoint_every;
            const bool by_time = o.checkpoint_after > duration::zero() && duration(clock::now() - last_checkpoint) >= o.checkpoint_after;
            if (by_count || by_time) {
                if (auto f = flush(); !f) {
                    return f;
                }
                return checkpoint_now();
            }
            return {};
        }
    };

    namespace {
        // A refused open lets go of what it took on every error return: the
        // descriptor (RULES 3.13: closed at once, never left to the
        // collector) and the key (RULES 3.17); released on success
        struct OpenGuard {
            AuditState& s;
            bool kept = false;

            explicit OpenGuard(AuditState& state) noexcept
            : s(state) {
            }

            OpenGuard(const OpenGuard&) = delete;
            OpenGuard& operator=(const OpenGuard&) = delete;

            ~OpenGuard() {
                if (kept) {
                    return;
                }
                if (s.file) {
                    (void)s.file.close();   // the open's own error is the one returned
                }
                s.let_go_of_key();
            }
        };
    }

    struct AuditAccess {
        static audit_file make(tracked_ptr<AuditState> s) noexcept {
            return audit_file(std::move(s));
        }
    };

    expected<size_t, io::error> AuditState::write(span<const byte> data) {
        return AuditAccess::make(tracked_ptr<AuditState>(this)).write(data);
    }

    expected<void, io::error> AuditState::close() {
        return AuditAccess::make(tracked_ptr<AuditState>(this)).close();
    }

    namespace {
        // A write on the blocking pool: the handle and the data held by the
        // job (the slice holds its owner: the job may outlive a frame let go
        // of)
        async::task<expected<size_t, io::error>> write_on_pool(audit_file self, slice<const byte> data) noexcept {
            co_return co_await async::spawn_blocking([self, data]() { return self.write(data); });
        }
    }
}

namespace sgcl::inline v1::slog {
    expected<audit_file, io::error> audit_file::open(const string& path, crypto::ed25519::private_key key, const audit_options& o) {
        using namespace detail;
        (void)key.public_key();   // a moved-from key: its logic_error here, before the file is touched (not at the first checkpoint)
        tracked_ptr<AuditState> s = make_tracked<AuditState>();
        s->path = std::string(path.as_string_view());
        s->o = o;
        s->key = std::make_unique<crypto::ed25519::private_key>(std::move(key));
        OpenGuard guard{*s};   // every error return below: the descriptor closed, the key let go of
        s->last_checkpoint = clock::now();
        line_hash("", 0, s->prev);
        auto f = io::open(path, io::open_flags::read | io::open_flags::write | io::open_flags::create | io::open_flags::append);
        if (!f) {
            return unexpected(f.error());
        }
        s->file = *f;
        auto st = f->stat();
        if (!st) {
            return unexpected(st.error());
        }
        s->size = st->size;
        if (s->size > 0) {
            // the last line, from the file's tail (a line at most MaxLine)
            const uint64_t take = std::min<uint64_t>(s->size, MaxLine + 2);
            std::string tail(size_t(take), '\0');
            auto r = f->read_at(span<byte>(reinterpret_cast<byte*>(tail.data()), tail.size()), s->size - take);
            if (!r || *r != tail.size()) {
                return unexpected(s->fail(std::errc::io_error, "its tail could not be read"));
            }
            if (tail.back() != '\n') {
                // a record cut short at the end (a crash in a write, or a write the file could not be cut back
                // after): not a change of the chain — verify_audit reports it as tail_cut; the program decides
                // (cut the file back to its last newline to continue it)
                return unexpected(io::error(io::errc::unexpected_eof, "audit", string(s->path + ": its last record is cut short (no newline after it)")));
            }
            const size_t from = tail.rfind('\n', tail.size() - 2);
            if (from == std::string::npos && take < s->size) {
                return unexpected(s->fail(std::errc::illegal_byte_sequence, "its last line is past 1 MiB"));
            }
            const std::string_view last = std::string_view(tail).substr(from == std::string::npos ? 0 : from + 1, tail.size() - 1 - (from == std::string::npos ? 0 : from + 1));
            Fields fl;
            const char* why = "";
            if (!parse(last, fl, why)) {
                return unexpected(s->fail(std::errc::illegal_byte_sequence, (std::string("its last line ") + why).c_str()));
            }
            if (!fl.sig.empty()) {
                unsigned char sig[64];
                const std::string msg = signed_text(fl.seq, fl.prev);
                if (!unb64_sig(fl.sig, sig) ||
                    !s->key->public_key().verify(span<const byte>(reinterpret_cast<const byte*>(msg.data()), msg.size()), span<const byte>(reinterpret_cast<const byte*>(sig), 64))) {
                    return unexpected(s->fail(std::errc::illegal_byte_sequence, "its last checkpoint does not verify under the key"));
                }
                s->last_is_checkpoint = true;
            }
            s->seq = fl.seq;
            line_hash(last.data(), last.size(), s->prev);
        }
        s->keep();
        guard.kept = true;
        return AuditAccess::make(std::move(s));
    }

    expected<size_t, io::error> audit_file::write(span<const byte> data) const {
        std::lock_guard g(_s->lock);
        if (_s->closed) {
            return unexpected(io::error(io::errc::closed, "audit", string(_s->path)));
        }
        if (_s->failed) {
            _s->let_go_of_buffers();
            return unexpected(*_s->failed);
        }
        const char* p = reinterpret_cast<const char*>(data.data());
        size_t n = data.size();
        expected<void, io::error> first_error;
        while (n) {
            const char* nl = static_cast<const char*>(std::memchr(p, '\n', n));
            const size_t part = nl ? size_t(nl - p) : n;
            if (_s->pending.size() + part > detail::MaxLine) {
                sgcl::detail::clear_buffer(_s->pending);
                if (nl) {
                    if (first_error) {
                        first_error = unexpected(io::error(io::errc::line_too_long, "audit", string(_s->path)));
                    }
                    p = nl + 1;
                    n -= part + 1;
                    continue;
                }
                return unexpected(io::error(io::errc::line_too_long, "audit", string(_s->path)));
            }
            if (!nl) {
                _s->pending.append(p, n);
                break;
            }
            expected<void, io::error> r;
            if (_s->pending.empty()) {
                r = _s->line(std::string_view(p, part));
            } else {
                _s->pending.append(p, part);
                r = _s->line(_s->pending);
                sgcl::detail::clear_buffer(_s->pending);
            }
            if (!r && first_error) {
                first_error = r;
            }
            if (_s->failed) {
                _s->let_go_of_buffers();
                return unexpected(*_s->failed);   // nothing more goes to a file left with a part line
            }
            p = nl + 1;
            n -= part + 1;
        }
        if (auto f = _s->flush(); !f && first_error) {
            first_error = f;
        }
        if (_s->failed) {
            _s->let_go_of_buffers();
        }
        if (!first_error) {
            return unexpected(first_error.error());
        }
        return data.size();
    }

    async::task<expected<size_t, io::error>> audit_file::async_write(const slice<const byte>& data) const noexcept {
        return detail::write_on_pool(*this, data);
    }

    expected<void, io::error> audit_file::checkpoint() const {
        std::lock_guard g(_s->lock);
        if (_s->closed) {
            return unexpected(io::error(io::errc::closed, "audit", string(_s->path)));
        }
        if (_s->failed) {
            _s->let_go_of_buffers();
            return unexpected(*_s->failed);
        }
        auto f = _s->flush();
        if (f) {
            f = _s->checkpoint_now();
        }
        if (_s->failed) {
            _s->let_go_of_buffers();
        }
        return f;
    }

    expected<void, io::error> audit_file::close() const {
        std::lock_guard g(_s->lock);
        if (_s->closed) {
            return {};
        }
        _s->closed = true;
        expected<void, io::error> r;
        if (_s->failed) {
            r = unexpected(*_s->failed);   // no checkpoint after a part line
        } else if (!_s->last_is_checkpoint && _s->seq > 0) {
            r = _s->checkpoint_now();
        }
        auto c = _s->file.close();
        _s->let_go_of_key();   // after the last checkpoint, whatever it gave: write and checkpoint refuse a closed file first
        _s->let_go_of_buffers();
        if (r && !c) {
            return unexpected(c.error());
        }
        return r;
    }

    string audit_file::path() const noexcept {
        return string(_s->path);
    }

    uint64_t audit_file::sequence() const noexcept {
        std::lock_guard g(_s->lock);
        return _s->seq;
    }

    namespace {
        // The chain checked as the lines come
        struct Verifier {
            const crypto::ed25519::public_key& key;
            audit_report report;
            uint64_t expected_seq = 1;
            char prev[detail::HashText] = {};
            std::string previous_file;   // the base name of the file before, as the next one's continue line names it
            bool done = false;

            void broken(const string& file, uint64_t line, uint64_t seq, std::string reason) {
                report.broken = audit_report::break_point{file, line, seq, string(reason)};
                done = true;
            }

            void line(const string& file, uint64_t number, std::string_view l, bool first_of_file, bool first_file) {
                detail::Fields f;
                const char* why = "";
                if (!detail::parse(l, f, why)) {
                    broken(file, number, 0, "line " + std::to_string(number) + " " + why);
                    return;
                }
                if (first_of_file && !first_file) {
                    if (!f.cont || f.file != detail::json_text(previous_file)) {
                        broken(file, number, f.seq, "the file does not continue " + previous_file + " (its first line names none, or another)");
                        return;
                    }
                } else if (first_of_file && first_file && f.cont) {
                    broken(file, number, f.seq, "the chain starts in an earlier file (" + std::string(f.file) + "), not given");
                    return;
                }
                if (f.seq != expected_seq) {
                    broken(file, number, f.seq, "line " + std::to_string(number) + " has the sequence " + std::to_string(f.seq) + ", " + std::to_string(expected_seq) + " expected");
                    return;
                }
                if (f.prev != std::string_view(prev, detail::HashText)) {
                    broken(file, number, f.seq,
                           first_of_file && !first_file ? "the hash of the last line of " + previous_file + " does not match audit_prev of line 1"
                                                        : "the hash of line " + std::to_string(number - 1) + " does not match audit_prev of line " + std::to_string(number));
                    return;
                }
                if (!f.sig.empty()) {
                    unsigned char sig[64];
                    const std::string msg = detail::signed_text(f.seq, f.prev);
                    if (!detail::unb64_sig(f.sig, sig) ||
                        !key.verify(span<const byte>(reinterpret_cast<const byte*>(msg.data()), msg.size()), span<const byte>(reinterpret_cast<const byte*>(sig), 64))) {
                        broken(file, number, f.seq, "the signature of line " + std::to_string(number) + " does not verify");
                        return;
                    }
                    report.signed_through = f.seq;
                }
                ++report.records;
                ++expected_seq;
                detail::line_hash(l.data(), l.size(), prev);
            }
        };
    }

    expected<audit_report, io::error> verify_audit(const vector<string>& files, const crypto::ed25519::public_key& key) {
        Verifier v{key};
        detail::line_hash("", 0, v.prev);
        std::string line;
        std::string chunk(size_t(64) << 10, '\0');
        for (size_t fi = 0; fi < files.size() && !v.done; ++fi) {
            const string& name = files[fi];
            auto f = io::open(name);
            if (!f) {
                return unexpected(f.error());
            }
            line.clear();
            uint64_t number = 0;
            uint64_t at = 0;
            bool too_long = false;
            for (;;) {
                auto r = f->read_at(span<byte>(reinterpret_cast<byte*>(chunk.data()), chunk.size()), at);
                if (!r) {
                    (void)f->close();
                    return unexpected(r.error());
                }
                if (*r == 0) {
                    break;
                }
                at += *r;
                size_t k = 0;
                while (k < *r && !v.done) {
                    const char* nl = static_cast<const char*>(std::memchr(chunk.data() + k, '\n', *r - k));
                    const size_t part = nl ? size_t(nl - (chunk.data() + k)) : *r - k;
                    if (line.size() + part > detail::MaxLine) {
                        too_long = true;
                        v.broken(name, number + 1, 0, "line " + std::to_string(number + 1) + " is past 1 MiB");
                        break;
                    }
                    line.append(chunk.data() + k, part);
                    k += part;
                    if (nl) {
                        ++k;
                        ++number;
                        v.line(name, number, line, number == 1, fi == 0);
                        line.clear();
                    }
                }
                if (v.done || too_long) {
                    break;
                }
            }
            (void)f->close();
            if (!v.done && !line.empty()) {
                if (fi + 1 == files.size()) {
                    v.report.tail_cut = true;   // the end of the chain: a record a crash cut, not a change of it
                } else {
                    v.broken(name, number + 1, 0, "line " + std::to_string(number + 1) + " is cut short");
                }
            } else if (!v.done && number == 0) {
                v.broken(name, 0, 0, "the file is empty");
            }
            v.previous_file = std::string(io::path::base(name).as_string_view());
        }
        v.report.tail_unsigned = v.expected_seq - 1 > v.report.signed_through;
        return v.report;
    }

    expected<audit_report, io::error> verify_audit(const string& file, const crypto::ed25519::public_key& key) {
        return verify_audit(vector<string>{file}, key);
    }
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<slog::detail::AuditState>() noexcept {
        return make_writer_table<slog::detail::AuditState>();
    }
}
