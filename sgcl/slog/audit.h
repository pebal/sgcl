//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// A tamper-evident log (DESIGN 625): an opt-in header, not included by
// sgcl/slog.h, since it names crypto's keys (crypto is above slog in the
// modules' order; the bodies are in the one library, src/slog/audit.cpp).
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/writer.h>
#include <sgcl/slog/rotating_file.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/writer.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::slog {
    // How an audit file is written
    struct audit_options {
        uint64_t checkpoint_every = 1000;                  // records between signed checkpoints; 0: time only
        duration checkpoint_after = minute;                // a checkpoint at the first record after this long; 0: count only
        slog::rotation rotation = {.max_size = uint64_t(100) << 20, .keep = 0};   // keep 0: audit files are never removed
        bool sync = true;                                  // each checkpoint (and close) synced to the medium (full_sync)
    };

    namespace detail {
        struct AuditState;   // src/slog/audit.cpp (the library's alone)
    }
}

namespace sgcl::inline v1::io::detail {
    // An audit file is a stream handle (io/detail/bind.h): its state bound
    template<>
    SGCL_API const WriterTable& writer_table<slog::detail::AuditState>() noexcept;
}

namespace sgcl::inline v1::slog {
    namespace detail {
        struct AuditAccess;

        // The test hook of a cut that fails: set, a failed write is not cut
        // back (the file left failed, as when ftruncate is refused)
        SGCL_API extern std::atomic<bool> audit_refuse_cut;

        // The test hook of the key's end: the private keys audit files have
        // let go of before the sweep (at close() and at a refused open)
        SGCL_API extern std::atomic<uint64_t> audit_keys_let_go;
    }

    // A tamper-evident log: an io writer for options::out with json = true.
    // Each JSON line gets two fields before its closing brace, "audit_seq"
    // (1, 2, ...) and "audit_prev" (base64url of the SHA-256 of the previous
    // line's bytes, the first line's of the empty text); every
    // checkpoint_every records or checkpoint_after a line
    // {"time":…,"level":"INFO","msg":"audit checkpoint","audit_seq":n,"audit_prev":…,"audit_sig":…}
    // whose signature is Ed25519 over "sgcl-audit-v1\n" + seq + "\n" +
    // audit_prev. A rotation signs a checkpoint into the old file, renames
    // it to path.<its last sequence, 20 digits> and starts the new one with
    // an "audit continue" line naming the old one ("audit_file") and
    // carrying its last hash, so the chain runs across files. Lines are
    // chained in one order: writes are serialised by the state's lock (an
    // audit log is low-rate). The private key is held in plain memory
    // (a unique_ptr in the state), never in managed memory, and let go of
    // (zeroed) at close() and at a refused open. A handle of one word;
    // copies are the same file.
    //     auto audit = slog::audit_file::open("audit.log", key).value();
    //     slog::logger log({.out = audit, .json = true});
    class audit_file
    : public io::mixin::writer<audit_file> {
    public:
        using families = sgcl::families<io::family::closer, io::family::writer>;

        // Every write form of the mixin (a text, a byte, copy_from and their
        // async forms) ends in write(span) below: each record is chained
        // whatever form wrote it, a line in parts held until its newline
        using io::mixin::writer<audit_file>::write;
        using io::mixin::writer<audit_file>::async_write;

        audit_file() = delete;   // made by open() only

        // Opens or continues the file: an existing file's last line is read
        // (from its tail) to take the sequence and the hash on; a last line
        // that is not an audit line, or a checkpoint whose signature does
        // not verify under the key's public half refuses to continue
        // (std::errc::illegal_byte_sequence, the reason in the error's path:
        // the program decides — verify_audit says where it broke); a last
        // record cut short (no newline after it: a crash in a write) is
        // io::errc::unexpected_eof, verify_audit's tail_cut. A refused open
        // closes the file it opened and lets go of the key (zeroed) before
        // it returns.
        // A moved-from key throws logic_error first, before the file is touched
        [[nodiscard]] SGCL_API static expected<audit_file, io::error> open(const string& path, crypto::ed25519::private_key key, const audit_options& o = {});

        // Complete lines only: a write is split at '\n' (a buffered
        // logger's batch is many lines); a part line is held until its
        // newline (one per file: writers that share it write whole lines,
        // as slog::logger does); a line over 1 MiB is
        // io::errc::line_too_long and not written, nor is one that is not a
        // JSON object (EINVAL). The bytes taken: all of data. A write the
        // file refuses or takes short (ENOSPC, EFBIG, EIO) is the error, the
        // file cut back to its last whole line and the chain to it (the
        // lines since then not written, the next record chained on what the
        // file holds); a cut that fails leaves the file failed: every later
        // write, checkpoint and close returns that error
        SGCL_API expected<size_t, io::error> write(span<const byte> data) const;

        // write(data) in a task: run on the blocking pool (a write takes the
        // state's lock and may sign, sync or rotate), the job holding the
        // slice and so its owner, as io::writer does for a writer without an
        // async_write of its own
        SGCL_API async::task<expected<size_t, io::error>> async_write(const slice<const byte>& data) const noexcept;

        // A signed checkpoint now
        SGCL_API expected<void, io::error> checkpoint() const;

        // A final checkpoint (unless the last line is one), then closed and
        // the private key let go of (zeroed), whatever the checkpoint gave;
        // a write or a checkpoint after it is io::errc::closed. A second
        // close does nothing
        SGCL_API expected<void, io::error> close() const;

        SGCL_API string path() const noexcept;

        // The sequence of the last line written
        SGCL_API uint64_t sequence() const noexcept;

        friend bool operator==(const audit_file& a, const audit_file& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::AuditAccess;
        friend struct io::detail::HandleAccess;

        explicit audit_file(tracked_ptr<detail::AuditState> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::AuditState>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<detail::AuditState> _s;
    };
}

namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<slog::audit_file> = true;
}

namespace sgcl::inline v1::slog {

    // What verify_audit found
    struct audit_report {
        uint64_t records = 0;             // lines verified, checkpoints included
        uint64_t signed_through = 0;      // the last sequence covered by a valid checkpoint
        struct break_point {
            string file;
            uint64_t line = 0;            // in its file, from 1
            uint64_t seq = 0;
            string reason;                // "the hash of line 41 does not match audit_prev of line 42", …
        };
        optional<break_point> broken;     // nullopt: the chain is whole up to the end
        bool tail_unsigned = false;       // records after the last checkpoint (they may have been cut)
        bool tail_cut = false;            // the last file ends in a record cut short (no newline: a crash in a write), not counted
    };

    // The files in order (the oldest first; a file's "audit continue" line
    // must name the one before): the chain checked line by line, a line at a
    // time in memory (one line, at most 1 MiB, and a hash: a file from
    // anywhere costs a linear scan). A change, an insertion or a removal of
    // any line up to the last valid checkpoint is a break; lines after it
    // may have been cut without trace (tail_unsigned); a last record cut in
    // its middle (no newline after it, in the last file) is tail_cut, not a
    // break (in an earlier file it is one: a rotated file ends whole). What the files alone
    // cannot show: the newest whole file(s) removed (a rotated file ends in
    // a checkpoint, so the files left verify whole, tail_unsigned false) —
    // compare signed_through and records with a sequence kept elsewhere
    // (audit_file::sequence() sent to another host or log at each
    // checkpoint) to see that nothing is missing at the end. An error only
    // for a file that cannot be read
    [[nodiscard]] SGCL_API expected<audit_report, io::error> verify_audit(const vector<string>& files, const crypto::ed25519::public_key& key);

    [[nodiscard]] SGCL_API expected<audit_report, io::error> verify_audit(const string& file, const crypto::ed25519::public_key& key);
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::slog::audit_options) == 128);
    static_assert(alignof(sgcl::slog::audit_options) == 8);
    static_assert(sizeof(sgcl::slog::audit_file) == 8);
    static_assert(alignof(sgcl::slog::audit_file) == 8);
    static_assert(sizeof(sgcl::slog::audit_report) == 64);
    static_assert(alignof(sgcl::slog::audit_report) == 8);
}
#endif
// ABI layout end
