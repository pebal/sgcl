//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/ldap/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ldap/error.h>

#include <sgcl/net/ldap/client.h>
#include <sgcl/async/mutex.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/ldap/detail/filter.h>
#include <src/net/ldap/detail/protocol.h>
#include <sgcl/core/deque.h>
#include <atomic>
#include <mutex>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::ldap {
    namespace detail {
        using LdapBlock = array<std::byte, 16384>;

        // What an operation waits for: the messages of its id until the last
        struct LdapPending {
            vector<asn1> messages;              // the protocolOps, each a view of its own message's bytes
            vector<vector<asn1>> controls;      // the controls of each
            async::promise<bool> done;          // true: the last came; false: the connection ended
            size_t cap = 0;                     // messages before the last taken at most (a search's max_entries); 0: no cap
            size_t byte_cap = 0;                // their bytes taken at most (a search's max_bytes); 0: no cap
            size_t count = 0;                   // the messages before the last taken so far
            size_t bytes = 0;                   // their bytes
            bool overflow = false;              // some came past a cap: a search's dropped, an extended operation ended
            bool single = false;                // answered by one message: an entry, a reference or an intermediate
                                                // response under its id ends the session (malformed, DESIGN 1017)
            bool keep_none = false;             // the messages before the last counted, not kept (an extended
                                                // operation's intermediate responses, which no result carries)
        };

        // The intermediate responses an extended operation takes at most, by
        // count and by bytes: the defaults of a search's max_entries and
        // max_bytes (types.h), the library's figures for one operation's
        // messages before its last; past either the operation answers
        // errc::limit_exceeded at once (DESIGN 1017)
        inline constexpr size_t LdapIntermediateCap = 100000;
        inline constexpr size_t LdapIntermediateByteCap = size_t(256) * 1024 * 1024;

        // Whether an operation is answered by one message alone (RFC 4511
        // §4.2-4.10: bind, modify, add, delete, modify DN, compare)
        constexpr bool ldap_single(uint32_t request) noexcept {
            return request == op::bind_request || request == op::modify_request || request == op::add_request || request == op::del_request ||
                   request == op::moddn_request || request == op::compare_request;
        }

        SGCL_API io::error ldap_ended(LdapClientState& s);

        SGCL_API void ldap_end(LdapClientState& s, io::error e);

        // The largest LDAPMessage the reader takes, its header included: one
        // past it is refused as "a message that is no BER element" as soon as
        // its header is read (a server's own bound; the read buffer holds one
        // message at most)
        inline constexpr size_t LdapMessageCap = size_t(64) << 20;

        // The read buffer given back once the client has ended and nobody
        // reads it (no reader, no StartTLS in its handover), under the lock
        // (DESIGN 1413): run by ldap_end and by whoever clears `reading` or
        // `handover`
        SGCL_API void ldap_let_go_buffer(LdapClientState& s) noexcept;

        // Whether the operation of the message is its last (not an entry, a
        // reference or an intermediate response)
        SGCL_API bool ldap_final(const asn1& op) noexcept;

        enum class LdapPump { done, timeout, ended };

        // Pages in a row with nothing in them after which a paged search ends
        // (truncated): a server that hands out new cookies and no entries
        inline constexpr size_t LdapMaxEmptyPages = 100;

        // Pages a paged search asks for at most (DESIGN 547): past them it ends
        // (truncated), whatever max_entries says
        inline constexpr size_t LdapMaxPages = 10000;

        // The next message id (RFC 4511 §4.1.1.1): 1 after INT32_MAX, never
        // 0 or negative, never the id of an operation still waiting. The
        // caller holds s.lock
        SGCL_API int32_t ldap_next_id(LdapClientState& s) noexcept;

        // A call held back (DESIGN 1055): a bind behind the operations in
        // flight, any call behind a bind (held, or sent and its response not
        // yet in), RFC 4511 §4.2.1. Made only when a call is held, never on
        // the common path
        struct LdapHeld {
            async::promise<bool> turn;          // true: its turn came (registered, its id given); false: the session ended
            tracked_ptr<LdapPending> pending;   // what it waits for (null: an UnbindRequest, which has no answer)
            int32_t id = 0;                     // given with its turn
            bool bind = false;                  // a BindRequest: it waits for every operation in flight to end
            bool admitted = false;              // its turn given (under s.lock), its promise set after the lock
        };

        // What ldap_register answers when nothing is registered
        enum : int32_t {
            LdapEnded = 0,          // the session ended
            LdapStartingTls = -1,   // StartTLS in progress: no other operation starts
            LdapHeldBack = -2,      // held back: `held` waits for its turn
        };

        // The operation registered under a new id (its id), or held back, or
        // refused. A bind (`bind`) goes out only when nothing is in flight,
        // nothing is held before it and no AbandonRequest is being written,
        // any other call only when no bind is in flight and nothing is held
        // before it; after an UnbindRequest has its turn every call is held
        // until the session's end answers it (DESIGN 1055). StartTLS (`handover`) registers under the
        // handover _co_start_tls took, with nothing in flight, under one hold
        // of the lock with its check; every other call is refused meanwhile
        SGCL_API int32_t ldap_register(LdapClientState& s, const tracked_ptr<LdapPending>& p, bool bind, bool handover, tracked_ptr<LdapHeld>& held);

        // The calls held back whose turn has come, registered and taken off
        // the list into `woken`, in their order (the caller holds s.lock and
        // sets their promises after it)
        SGCL_API void ldap_admit(LdapClientState& s, vector<tracked_ptr<LdapHeld>>& woken);

        // The promises of the calls ldap_admit gave a turn, set outside the lock
        SGCL_API void ldap_wake(vector<tracked_ptr<LdapHeld>>& woken);

        // the bytes lent to the write, the caller awaiting it
        SGCL_API async::task<expected<void, io::error>> ldap_write(tracked_ptr<LdapClientState> s, span<const byte> bytes) noexcept;

        inline async::task<> ldap_read_task(tracked_ptr<LdapClientState> s) noexcept;

        // After an operation read: the reader task for those still waiting,
        // unless StartTLS takes the connection
        SGCL_API void ldap_pass_reading(const tracked_ptr<LdapClientState>& s);

        // An operation sent, its messages waited for: the pending entry once
        // its last message came; the end of the session, or the timeout.
        // Reading has no task of its own while one operation runs (as Go's
        // client reads in the goroutine that waits): the operation that
        // finds no one reading reads, gives every message to the operation
        // of its id and stops after its own last one (or at the read
        // deadline of its timeout, the connection kept); operations still
        // waiting then get the reader task, this function without an
        // operation (no deadline, each waits for its own), which reads
        // until none is left. One frame for the request, the reading and
        // the answer. A bind's request comes encoded in `secret` (wiping
        // storage, the operation empty): its message is made in wiping
        // storage too and both are zeroed once written (RULES 3.17). A
        // request ldap_register holds back waits for its turn first, its
        // timeout running from the call; past it nothing of it was sent, and
        // a bind ends the session as at its timeout after its request
        // (DESIGN 1055). An operation given up at its timeout leaves pending
        // before its AbandonRequest is written, so that a bind held behind it
        // goes first, the AbandonRequest after the BindResponse
        SGCL_API async::task<expected<tracked_ptr<LdapPending>, io::error>> ldap_exchange(tracked_ptr<LdapClientState> s, asn1 operation, vector<asn1> controls,
                                                                                      bool handover = false, size_t cap = 0, size_t byte_cap = 0,
                                                                                      crypto::secret_bytes secret = crypto::secret_bytes()) noexcept;

        inline async::task<> ldap_read_task(tracked_ptr<LdapClientState> s) noexcept {
            (void)co_await ldap_exchange(s, asn1(), vector<asn1>());
        }

        // The last message's result, success or the error of the operation op
        SGCL_API expected<result, io::error> ldap_outcome(const LdapPending& p, uint32_t want, const char* op, bool compare = false);
    }
}

namespace sgcl::inline v1::net::ldap {
    namespace detail {
        struct LdapClientState {
            net::connection conn;
            tracked_ptr<LdapBlock> block = make_tracked<LdapBlock>();
            async::mutex write_lock;
            std::mutex lock;
            map<int32_t, tracked_ptr<LdapPending>> pending;
            int32_t next_id = 0;
            optional<io::error> end;
            std::atomic<bool> closed = {false};
            bool tls = false;
            string server;
            duration timeout = 30 * second;
            bool reading = false;               // an operation or the reader task reads the connection
            bool handover = false;              // StartTLS on its way: no other operation starts
            bool binding = false;               // a BindRequest sent (or being sent), its response not in: no PDU goes out (RFC 4511 §4.2.1)
            size_t writing = 0;                 // AbandonRequests being written: a bind waits for them
            bool unbinding = false;             // the UnbindRequest has its turn: nothing more is sent (RFC 4511 §4.3)
            deque<tracked_ptr<LdapHeld>> held;  // the calls held back, in their order (DESIGN 1055)
            vector<int32_t> abandon_after;      // operations given up while a bind was in flight: abandoned after its response
            // What came and was not yet given out, the reader's (the one
            // whose `reading` is set, outside the lock): one message at most,
            // which the reader refuses past 64 MiB (LdapMessageCap; a message
            // of 64 MiB is taken: LdapBuffer.AMessageOf64MiBIsTakenAndOneByteMoreRefused),
            // and what came after it in the same reads; back to BufferKeep (64
            // KB) once read out (consume_buffer, DESIGN 561). Counted (DESIGN
            // 1413), given back at every end of the client (ldap_end, or the
            // reader as it stops when the end came while it read:
            // ldap_let_go_buffer), never left to the sweep but where the client
            // is let go of unclosed with a message begun, whose bytes then
            // wait for it, counted (LdapDroppedPlain.*)
            sgcl::detail::CountedString buf;
        };
    }
}
