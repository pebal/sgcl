//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/async/event.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <src/net/tls/detail/handshake.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/function.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <utility>
#include <vector>

// A TLS 1.3 (or 1.2) connection over a transport (a net::connection): the
// transport under net::connection's ConnImpl, beside the sockets. The
// handshake runs in the constructor's caller (client(), before a handle is
// given out); then a read opens records as it needs them and a write seals
// its data into records. The work without I/O — records framed, opened
// and sealed, messages fed to the handshake machine — is done by the
// methods here, and each operation that waits comes as two thin loops
// around them, a thread's (the transport's read and write) and a task's
// (their async_ forms).
//
// Full duplex, as every connection of the module: a read and a write may
// run at once (ConnImpl takes one of each at a time). What both use, the
// keys of the writing direction and the buffer a record is sealed into, is
// held under a mutex of the record: a write takes it for each record it
// sends, and a read that must send something (the answer to a KeyUpdate
// that asks for one, a fatal alert) takes it for that record, so that the
// two interleave by whole records.
//
// A failure is of its direction, each recorded in a field of its own: a
// write's (the transport refused, a write deadline) in _write_broken, under
// the record mutex, which only the writes look at; the read goes on with
// what the transport gives it (the records the framer holds, its end, its
// error). A read's (a record it cannot open, a fatal alert of the peer) in
// _read_broken, written by the read side alone (the reads are one at a
// time, ConnImpl's read lock) and read by it without a lock; it reaches the
// writes through an atomic the read side stores after it: the alert this
// side sends (_want_alert, whose exchange under the record mutex copies the
// read's error into _write_broken), or for an alert of the peer, which is
// answered with nothing, _read_fatal.
//
// The secrets (the keys of both directions, the handshake machine's) and
// every plaintext buffer are in unmanaged blocks, zeroed when done with;
// the object itself is managed (it holds the transport's handle and the
// handshake's result).
namespace sgcl::inline v1::net::tls::detail {
    using sgcl::io::detail::fail;

    // The bytes of the write queue: a vector whose growth writes nothing
    // into the new room (a record is sealed into it at once; a zeroing
    // std::vector<uint8_t> wrote every byte of a large response's records
    // twice)
    template<class T>
    struct NoZeroAllocator : std::allocator<T> {
        template<class U>
        struct rebind {
            using other = NoZeroAllocator<U>;
        };

        NoZeroAllocator() noexcept = default;

        template<class U>
        SGCL_INLINE_HOT NoZeroAllocator(const NoZeroAllocator<U>&) noexcept {
        }

        template<class U>
        SGCL_INLINE_HOT void construct(U* p) noexcept {
            ::new (static_cast<void*>(p)) U;
        }

        template<class U, class... A>
        SGCL_INLINE_HOT void construct(U* p, A&&... a) noexcept(std::is_nothrow_constructible_v<U, A...>) {
            ::new (static_cast<void*>(p)) U(std::forward<A>(a)...);
        }
    };

    using QueueBytes = std::vector<uint8_t, NoZeroAllocator<uint8_t>>;

    // What a server's first ClientHello asked for, given to the program's
    // choice of an identity (tls::config::identity_for)
    struct HelloInfo {
        string server_name;                     // SNI; empty: none
        vector<string> alpn;                    // offered, in the client's order
    };

    // The identities chosen for one connection, as the machine signs with
    // them, and what keeps their keys
    struct SelectedIdentities {
        vector<ServerIdentity> identities;
        vector<tracked_ptr<const void>> keep;
        tracked_ptr<const void> counted;    // the identity's state whose use co_select took (DESIGN 1145), given back at the handshake's end
    };

    // That use given back (end_identity_use, src/net/tls_state.h): the
    // state's word, as SelectedIdentities::counted holds it
    SGCL_API void end_identity_use(const tracked_ptr<const void>& state) noexcept;

    // A listener's places of one connection (config::max_handshakes and
    // the address's share), shared by its handshake and, past the
    // deadline, by the choice of identities still running for it (DESIGN
    // 1244, round 1): each holder leaves once, and the last one out gives
    // the places back, so a choice that outlives its handshake still
    // counts against the caps until it ends. Managed: the handshake's task
    // and the choice's share it
    struct HandshakePlace {
        std::atomic<int> holders = 1;                 // the handshake's; one more for a choice it abandoned
        function<void()> release;                     // the listener's places given back (noexcept)

        void leave() noexcept {
            if (holders.fetch_sub(1, std::memory_order_acq_rel) == 1 && release) {
                release();
            }
        }
    };

    // One choice of identities raced against its handshake's deadline
    // (DESIGN 1244): the choice may answer after the handshake ended, and
    // one compare-exchange on `state` decides who has the identity's use,
    // the choice delivering it (Delivered) or the handshake abandoning the
    // choice (Abandoned); a choice that finds itself abandoned gives back
    // the use it took, a handshake that finds the choice delivered as its
    // deadline passed gives back `counted`. Managed: the choice's task and
    // the handshake share it, the task outliving the handshake under a
    // listener (outside one the handshake waits for its end: `ended`)
    struct SelectionClaim {
        static constexpr int Open = 0;
        static constexpr int Delivered = 1;
        static constexpr int Abandoned = 2;
        std::atomic<int> state = Open;
        tracked_ptr<const void> counted;              // written by the choice before it delivers, read by the handshake after
        function<void(const string&)> on_error;       // config::on_error, set as the choice is made
        duration bound = duration::max();             // config::identity_for_timeout in effect, set as the choice is made
        tracked_ptr<HandshakePlace> place;            // the listener's places the choice holds once abandoned: written by the handshake before its claim, left by the choice after it finds that claim
        optional<async::event> ended;                 // outside a listener: set by the choice as it ends once abandoned, the handshake waiting for it (round 2); written as place is
    };

    using IdentitySelector = function<async::task<expected<SelectedIdentities, io::error>>(HelloInfo, tracked_ptr<SelectionClaim>)>;

    class TlsImpl;   // src/net/tls/detail/impl_state.h (the library's alone)
}
