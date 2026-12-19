//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/compress/zip.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/counted_engine.h>
#include <sgcl/compress/detail/source.h>
#include <sgcl/compress/detail/zip_crypt.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/zip.h>
#include <sgcl/compress/detail/files.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/io/writer.h>
#include <src/compress/detail/key_holders.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::zip::detail {
    struct Archive {
        Source source;
        // The entries, the slice of the buffer the open read them into,
        // taken over from its vector (detail::VectorRelease): no container
        // holds them any more, nothing destroys them one by one, and they
        // die with the buffer, which the collector frees when neither this
        // state nor a slice reaches it (RULES 3.7, elements shared with no
        // single owner: the state, its copies and every slice the program
        // took). entries() hands this slice out, whose owner is the buffer
        // itself, so a slice the program keeps reads every entry whatever
        // became of the archive. Kept in a vector (e054f9892, e05ec244a),
        // the entries were destroyed by the vector's destructor in the sweep
        // of a dropped archive's state, under a slice still read. An entry
        // holds managed words (its strings, its vector, its time's zone) and
        // plain values alone, so one never destroyed leaves nothing behind
        slice<const entry> entries;
        string comment;
        // the options' password, plain memory: set before the archive is
        // given out, never replaced; close() clears its text (RULES 3.17)
        // under `lock`, under which an entry's reader copies it
        std::unique_ptr<ZipPassword> password;
        std::mutex lock;
        // close() was called: stored under lock, beside the password's
        // clearing; read under it by an entry's first read, and without it
        // by every read of an encrypted entry, which then lets its keys go
        // (DESIGN 1016)
        std::atomic<bool> closed{false};
        // The readers that made keys from the password, which close()
        // reaches (under lock; held weakly; DESIGN 1023 B2)
        KeyHolders<EntryReader> readers;
        // The open's limits: the bounds of read(), reader() and extract
        // given none (DESIGN 1023 B3)
        limits limit;
    };
}
namespace sgcl::inline v1::compress::zip::detail {
    struct WriterState {
        io::writer out;
        uint64_t offset = 0;              // the bytes written to out
        ManagedOutput central;            // managed (detail/block.h): the central records so far, 46 bytes and the name, extra and comment an entry; the end records after them at the close, written as they are, then let go of
        uint64_t count = 0;
        string comment;
        bool closed = false;
        optional<io::error> error;        // the first error given, as the entry writers give it: nothing is written after it
        optional<compress::error> failure;   // the same, as the archive's writer gives it
        uint64_t current = 0;             // the number of the entry being written (1 based; 0: none)
        // The local header a task's create made, counted in offset, written
        // with the entry's first bytes (one write for both): plain, one
        // entry's header (30 bytes, the name and the extra fields: at most
        // 64 KB and some), let go of once written (the data of one call
        // pair, never more than one header)
        std::vector<uint8_t> head;   // plain: counted by head_counted (set_head, drop_head); one local header (at most 64 KB and some), let go of once written (CompressCounted_Tests)
        compress::detail::CountedBytes head_counted;
        OutputStage stage;                // the bytes of a task's write (a local header, a descriptor, the directory): managed, as the write may run on the pool (block.h)
        zip::method method = zip::method::deflate;     // the options': create(name)'s method, the level, the password and its encryption
        optional<compress::level> level;
        std::unique_ptr<ZipPassword> password;          // plain memory, zeroed when it goes
        zip::encryption encryption = zip::encryption::aes256;
        // The engine: the names written, against the archive's symbolic
        // links (as extract checks them), std strings in sorted and hashed
        // sets (files.h), let go of at the close; a writer let go of before
        // then keeps them until the sweep, counted (DESIGN 1417; before,
        // unseen by the collector's trigger: the coordinator's decision of
        // 2026-10-31, the figures in DESIGN 872)
        WrittenNames names;
        optional<std::pair<uint32_t, uint64_t>> sized;   // the CRC-32 and the size the next local header holds (WriterAccess::add_stored)
        uint64_t sized_entry = 0;         // the entry whose local header holds them: its data comes with no descriptor
        tracked_ptr<zip::detail::EntryWriter> entry_writer;   // the current entry's writer (a cycle through its _s: collected)
        uint64_t number = 0;              // the entries begun

        // e kept as the first error, unless one is kept already; the one
        // kept. Neither a failure of out nor the caller's mistake comes
        // from data read: the archive's error has no place
        SGCL_INLINE_HOT const io::error& keep(const io::error& e, const compress::error& archive) noexcept {
            if (!error) {
                error = e;
                failure = compress::detail::no_place(archive);
                let_go();
            }
            return *error;
        }

        // The work ended (closed, or the first error kept): the password
        // zeroed now, not when the state is swept (RULES 3.17, review F6),
        // the names, the central records and a pending header let go of
        SGCL_INLINE_HOT void let_go() noexcept {
            password.reset();
            names.clear();
            central = ManagedOutput();
            drop_head();
        }

        // A task's local header kept until its first bytes come, counted
        SGCL_INLINE_HOT void set_head(std::vector<uint8_t>&& h) noexcept {
            head = std::move(h);
            head_counted.set(head.capacity());
        }

        // The header written: let go of
        SGCL_INLINE_HOT void drop_head() noexcept {
            head = std::vector<uint8_t>();
            head_counted.set(0);
        }

        SGCL_INLINE_HOT const io::error& keep(const io::error& e) noexcept {
            return keep(e, compress::detail::no_place(e));
        }
    };
}

namespace sgcl::inline v1::compress::zip::detail {
    // A whole entry stored (e's name, time, mode; its method store) with
    // its CRC-32 and sizes in the local header and no data descriptor:
    // what a reader that streams a stored entry needs (Java's
    // ZipInputStream; an OpenDocument package's mimetype, ODF 1.3 Part 2,
    // 3.3). Its local header has no extra field, so that its name stands at
    // 30 and its data at 30 plus the name's length (3.3: the media type at
    // 38); the extended timestamp of e's time is in the central record
    // alone. Under encryption, or past 4 GiB, it is written as create(e)
    // writes it.
    struct WriterAccess {
        static expected<void, error> add_stored(const writer& w, const entry& e, span<const byte> data);

        // add's whole entry with the time, the mode and the comment of e
        // (a package written again from another keeps its entries' own),
        // of e's method; an empty one stored, as add stores it
        static expected<void, error> add(const writer& w, const entry& e, span<const byte> data);

        // Whether the writer still holds the options' password (the tests:
        // it is let go at close)
        static bool holds_password(const writer& w) noexcept {
            return bool(w._s->password);
        }
    };

    // Whether an archive still holds the options' password (the tests: it
    // is let go at close), and its registry's size
    struct ArchiveAccess {
        static bool holds_password(const archive& a) noexcept {
            std::lock_guard<std::mutex> g(a._impl->lock);
            return a._impl->password && !a._impl->password->text().empty();
        }

        // The entries of the registry of the readers that made keys, expired
        // ones included (the tests: its bound, key_holders.h)
        static size_t readers(const archive& a) noexcept {
            std::lock_guard<std::mutex> g(a._impl->lock);
            return a._impl->readers.size();
        }
    };
}
