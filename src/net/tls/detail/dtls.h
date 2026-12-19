//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/error.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/tls/detail/handshake.h>
#include <src/net/tls/detail/messages.h>
#include <src/net/tls/detail/server_handshake.h>
#include <src/net/tls/detail/types.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <vector>

// One DTLS association (RFC 6347, RFC 9147) as a machine without input or
// output of its own: datagrams in (datagram()), the time (timer() when
// deadline() comes), the application's messages in (seal()); datagrams out
// (`out`), the peer's messages out (`app`). The handshake is the TLS
// machines' in their DTLS mode; this layer adds what datagrams need:
//
// - handshake messages fragmented to the MTU and reassembled by
//   message_seq, each message's fragments kept as at most 64 runs, at
//   most 16 messages ahead and 512 KiB buffered, the declared length held
//   only as far as bytes came (64 KiB a message, 256 KiB a Certificate);
//   a fragment written once into its run, two runs a gap joins made one
//   by copying the shorter into the longer (no byte copied more than
//   log2 of the message's length times);
// - flights: a flight retransmitted on a timer that starts at
//   DtlsParams::retransmit and doubles to 60 s (RFC 6347 §4.2.4, RFC 9147
//   §5.8), until the peer's next flight (any new message: the implicit
//   acknowledgement) or, in 1.3, until ACKs cover it (§7); DTLS 1.2's last
//   flight sent again when the peer's last flight comes again;
// - DTLS 1.3's ACKs: the client's final flight and every post-handshake
//   message acknowledged; an ACK taken for the records it names alone;
// - KeyUpdate (1.3, §8): the new write keys only once the record of the
//   KeyUpdate is acknowledged — an ACK of other records never switches
//   them — the old ones meanwhile (no stall), no second KeyUpdate before;
//   the peer's taken into a new read epoch, the old kept beside it; a
//   peer's KeyUpdate while the read epoch of its last one has opened no
//   record (sent before its last was acknowledged) fails the association:
//   one read epoch ahead at most;
// - epochs: 1.2's 0 and 1 (change_cipher_spec), 1.3's 0, 2, 3 and on; a
//   replay window per read epoch under keys (none for epoch 0, below), a
//   record marked only once it opens;
// - handshake messages in the clear (epoch 0) only where the version
//   sends them: DTLS 1.3's hellos, DTLS 1.2's handshake up to the peer's
//   ChangeCipherSpec; once the handshake keys are read (1.3) or the
//   ChangeCipherSpec has come (1.2) none is taken, what such records left
//   buffered dropped, and epoch 0 itself once the peer writes protected;
//   a KeyUpdate never in the clear; a replay window only for records
//   under keys, moved once a record opens (records in the clear are
//   anyone's: they are de-duplicated by message_seq, a ChangeCipherSpec
//   by the machine's state); a fragment in the clear that adds no bytes
//   changes nothing; a message of fragments in the clear that a later one
//   contradicts (type, length) begun again from the later one; a server
//   in its handshake answers a copy of the ClientHello in the clear (an
//   old message_seq) with its flight, the clear over or not (§5.8.1), and
//   takes nothing else from it;
// - alerts: only those of the epoch the peer now writes in, or one before
//   the peer has sent anything protected; a plaintext alert after that is
//   anyone's and dropped (§4.1.2.7 of RFC 6347: invalid records dropped).
//
// A server's first datagram (first_datagram) is answered statelessly when
// it carries no cookie (stateless(): the engine to drop). The machines hold
// managed values: an engine lives in a managed object or a frame.
namespace sgcl::inline v1::net::tls::detail {
    struct DtlsParams {
        size_t mtu = 1200;                          // the largest datagram, the records' bytes
        int64_t retransmit = 1000000000;            // the first retransmission's wait, ns
        int64_t retransmit_max = 60000000000;       // the longest, ns
        size_t app_queue = 256;                     // the peer's messages kept until read; past it the newest dropped
        size_t cid_size = 0;                        // reserved (connection ids)
    };

    enum class DtlsStatus : uint8_t { handshaking, established, failed, closed };


    struct DtlsEngineAccess;

    class DtlsEngine {
    public:
        SGCL_API DtlsEngine(const ClientSettings& settings, const DtlsParams& p);
        SGCL_API DtlsEngine(const ServerSettings& settings, const DtlsParams& p);
        SGCL_API ~DtlsEngine();

        DtlsEngine(const DtlsEngine&) = delete;
        DtlsEngine& operator=(const DtlsEngine&) = delete;

        // The client's first flight
        SGCL_API void start(int64_t now);

        // A server's first datagram from its peer: a ClientHello in a record
        // of epoch 0, whole; false when it is none (the datagram dropped).
        // When it has no cookie the reply is in `out` and stateless() holds
        SGCL_API bool first_datagram(const uint8_t* p, size_t n, int64_t now);

        SGCL_INLINE_HOT bool stateless() const noexcept {
            return _stateless;
        }

        SGCL_API void datagram(const uint8_t* p, size_t n, int64_t now);

        // A retransmission due (now >= deadline())
        SGCL_API void timer(int64_t now);

        // The current flight no longer sent again on the timer (deadline() 0 until the next flight); the peer's
        // copies of its last flight are still answered with it
        SGCL_API void stop_timer() noexcept;

        // When timer() is wanted next (ns of the clock's); 0: none
        SGCL_INLINE_HOT int64_t deadline() const noexcept {
            return _deadline;
        }

        // The largest message seal() takes
        SGCL_API size_t max_message() const noexcept;

        enum class Seal : uint8_t { ok, too_big, not_ready };

        // One message as one record of application data, a datagram into `out`
        SGCL_API Seal seal(const uint8_t* p, size_t n);

        // close_notify into `out`; nothing is sealed after it
        SGCL_API void close_notify();

        // A KeyUpdate (1.3) of this side's, asking the peer for one when
        // `request`; false when one is outstanding or the version is 1.2
        SGCL_API bool key_update(bool request);

        SGCL_INLINE_HOT DtlsStatus status() const noexcept {
            return _status;
        }

        // Why the association failed: its alert (the peer's when
        // peer_failed())
        SGCL_INLINE_HOT const optional<Alert>& alert() const noexcept {
            return _alert;
        }

        SGCL_INLINE_HOT bool peer_failed() const noexcept {
            return _peer_alert;
        }

        SGCL_INLINE_HOT bool is_server() const noexcept {
            return (bool)_server;
        }

        // Tls12 or Tls13 once known
        SGCL_API uint16_t version() const noexcept;

        SGCL_API const ClientResult& client_result() const noexcept;
        SGCL_API const ServerResult& server_result() const noexcept;
        SGCL_API crypto::x509::reason verify_reason() const noexcept;
        // A client's: the server's OCSP response and retry configs given
        // back once the handshake is done, nothing reading them after it
        // (DESIGN 1413); a server's: nothing
        SGCL_API void let_go_result_bytes() noexcept;
        SGCL_API ExportAnswer export_keying_material(string_view label, span<const byte> context, span<byte> out) const noexcept;

        // The end of the association's work (closed, its task ended): every
        // epoch's keys, the exporter's secret, the resumption secret and
        // what the handshake still holds zeroed now; nothing is read,
        // sealed or sent after it, export_keying_material is false. A
        // failure (the association's own alert or the peer's) does the same
        // at once; the peer's close_notify zeroes the read side's keys and
        // the resumption secret (nothing is read after it)
        SGCL_API void wipe() noexcept;

        bool wiped() const noexcept {
            return _wiped;
        }

        // The epochs written and read now (the tests')
        SGCL_API uint64_t write_epoch() const noexcept;
        SGCL_API uint64_t read_epoch() const noexcept;

        // The datagrams to send, in order (taken by the caller)
        std::vector<std::vector<uint8_t>> out;   // plain: one step's datagrams (a flight at the MTU, an ACK, a record, an alert), taken whole by the caller under the association's lock after every step (the engine left with an empty vector); nothing of it waits for the sweep (DESIGN 1413)

        // The peer's messages, in order (taken by the caller)
        std::deque<std::vector<uint8_t>> app;   // plain: what one datagram opened, at most DtlsParams::app_queue messages, taken whole by the caller after every step into the association's managed queue (DESIGN 1413)

        // The messages dropped: the queue full, or records that do not open
        uint64_t app_dropped = 0;
        uint64_t records_dropped = 0;

        // A client's NewSessionTicket made a session: the machine's step and action (tls's session cache)
        std::function<void(const Step&, const Action&)> on_ticket;

    private:
        friend struct DtlsEngineAccess;

        // A message of our flight: its body and the fragments ACKs named
        // (1.3, at most MaxRanges); complete here, as the counted vector of
        // them (_flight) needs it (dtls.cpp: its functions)
        struct OutMessage {
            uint8_t type = 0;
            uint16_t seq = 0;
            uint64_t epoch = 0;
            sgcl::detail::CountedVector<uint8_t> body;                          // counted, as the engine's _flight
            sgcl::detail::CountedVector<std::pair<uint32_t, uint32_t>> acked;   // 1.3: the fragments ACKs named, at most MaxRanges
            bool post = false;                                                  // a post-handshake message (1.3: NewSessionTicket, KeyUpdate)
            bool switched = false;                                              // a KeyUpdate whose acknowledgement switched the keys

            bool done() const noexcept;
            ~OutMessage();
            OutMessage() = default;
            OutMessage(OutMessage&&) = default;
            OutMessage& operator=(OutMessage&&) = default;
        };

        // A record our flight went in (1.3): its number and the fragment
        struct SentRecord {
            uint64_t epoch = 0;
            uint64_t seq = 0;
            size_t message = 0;
            uint32_t off = 0;
            uint32_t len = 0;
        };

        struct InMessage;
        struct WriteEpoch;
        struct ReadEpoch;

        void _init();
        const Step& _feed(const Bytes& message, uint16_t seq);
        void _run(const Step& step, bool post_handshake);
        void _fail(const Alert& a, bool send);
        void _send_flight(bool unacked_only);
        void _arm(int64_t now, bool reset);
        void _flush(std::vector<uint8_t>& d);
        bool _record(WriteEpoch& w, uint8_t type, const uint8_t* p, size_t n, std::vector<uint8_t>& d);
        size_t _overhead(const WriteEpoch& w) const noexcept;
        WriteEpoch& _current_write();
        WriteEpoch* _write_of(uint64_t epoch);
        ReadEpoch* _read_of(uint64_t epoch);
        void _records(const uint8_t* p, size_t n, bool first);
        void _content(uint8_t type, uint64_t epoch, uint64_t seq, const uint8_t* p, size_t n, bool protected_record);
        void _fragments(uint64_t epoch, uint64_t seq, const uint8_t* p, size_t n, bool protected_record);
        void _deliver();
        void _ack(const uint8_t* p, size_t n);
        void _send_ack();
        void _note_ack(uint64_t epoch, uint64_t seq);
        void _flight_done();
        void _peer_key_update(const uint8_t* body, size_t n);
        void _install_next_write();
        bool _handshake_done() const noexcept;
        bool _plain_takes(uint8_t type) const noexcept;
        void _end_plain();
        void _drop_plain_epoch();
        void _settle() noexcept;
        void _wipe_reads() noexcept;

        DtlsParams _p;
        optional<ClientHandshake> _client;
        optional<ServerHandshake> _server;
        bool _dtls13_possible = true;
        bool _dtls12_possible = false;
        bool _plain_over = false;               // no handshake message taken in the clear any more (1.3: the handshake keys read; 1.2: the peer's ChangeCipherSpec)
        DtlsStatus _status = DtlsStatus::handshaking;
        optional<Alert> _alert;
        bool _peer_alert = false;
        bool _stateless = false;
        int64_t _now = 0;
        int64_t _deadline = 0;
        int64_t _wait = 0;                      // the timer's current wait
        size_t _retransmissions = 0;            // of the flight now
        int64_t _last_dup_resend = -(int64_t(1) << 62);   // our flight sent again for the peer's copy, last
        uint16_t _peer_flight_first = 0;        // the first message of the peer's latest flight
        uint16_t _out_seq = 0;                  // the next message_seq written
        uint16_t _in_next = 0;                  // the next message_seq expected
        uint64_t _first_record_seq = 0;         // a server's: the first hello's record number (its reply's)
        bool _new_flight = true;                // the next message written starts a flight
        bool _flight_timed = false;             // the flight is retransmitted on the timer
        bool _final_flight12 = false;           // DTLS 1.2: our flight is the handshake's last
        bool _resent_this_datagram = false;
        bool _peer_protected = false;           // a record of the peer's opened under keys
        bool _key_update_out = false;           // our KeyUpdate sent and not yet acknowledged
        bool _closed_write = false;
        bool _reads_wiped = false;              // the read side's keys and the resumption secret zeroed (the peer's close_notify)
        bool _wiped = false;                    // every secret zeroed (wipe(): closed, failed)
        uint64_t _forgeries = 0;                // records that did not open under keys (RFC 9147 §4.5.3)
        // Counted plain memory (src/core/detail/counted_memory.h, DESIGN
        // 1399, 1413), the association's own while it works: our flight (its
        // messages' bodies and the fragments ACKs named; one flight of our
        // machine's, the program's chain at most), the records it went in
        // (1.3), the peer's messages being reassembled (MaxBuffered, 512
        // KiB, at most 16 messages ahead, each its runs) and the records to
        // acknowledge; all of it given back by wipe(), which every end of
        // the association's work runs (closed, failed, timed out, replaced,
        // its task ended), the sweep only a net:
        // DtlsDroppedPlain.AHandshakeInFragmentsNeverCompletedLeavesNoPlainMemory
        sgcl::detail::CountedVector<OutMessage> _flight;
        sgcl::detail::CountedVector<SentRecord> _sent;
        std::map<uint16_t, InMessage, std::less<uint16_t>, sgcl::detail::CountedAllocator<std::pair<const uint16_t, InMessage>>> _in;
        size_t _in_bytes = 0;
        sgcl::detail::CountedVector<std::pair<uint64_t, uint64_t>> _to_ack;   // 1.3: record numbers to acknowledge, sorted, unique, at most 2 × an ACK's (_note_ack)
        // the epochs' keys (zeroed by wipe(), RULES 3.17), one record each of a few hundred bytes
        std::vector<std::unique_ptr<WriteEpoch>> _writes;   // plain: our epochs, at most the current one, the one before it and those a flight still sends under (_flight_done); given back by wipe(), every end's (DtlsDroppedPlain.AnAssociationLetGoOfAfterItsHandshakeLeavesNoPlainMemory) (DESIGN 1413, 1423)
        std::vector<std::unique_ptr<ReadEpoch>> _reads;   // plain: the peer's epochs, the current one, one KeyUpdate ahead and the one before (_records); given back by wipe(), as _writes (DESIGN 1413, 1423)
        // what the accessors answer once wipe() gave the epochs back: the
        // epochs' numbers and the largest message as they were then
        uint64_t _ended_write_epoch = 0;
        uint64_t _ended_read_epoch = 0;
        size_t _ended_max_message = 0;
        Cipher _cipher = Cipher::aes_128_gcm_sha256;
    };

    // The tests' and the fuzz harnesses' way into an engine (tests/net/dtls, tests/net/dtls/fuzz)
    struct DtlsEngineAccess {
        // An ACK's body as if it came protected
        SGCL_API static void ack(DtlsEngine& e, const uint8_t* body, size_t n);

        // The record numbers that carry the current flight's KeyUpdate, and all of the flight's
        SGCL_API static std::vector<std::pair<uint64_t, uint64_t>> key_update_records(const DtlsEngine& e);
        SGCL_API static std::vector<std::pair<uint64_t, uint64_t>> flight_records(const DtlsEngine& e);

        // Handshake fragments (a record's content) as if they came in a record of `epoch`
        SGCL_API static void fragments(DtlsEngine& e, uint64_t epoch, uint64_t seq, const uint8_t* p, size_t n, bool protected_record);

        // What reassembly holds: messages and bytes; the largest number of ranges of one message
        SGCL_API static size_t buffered_messages(const DtlsEngine& e) noexcept;
        SGCL_API static size_t buffered_bytes(const DtlsEngine& e) noexcept;
        SGCL_API static size_t widest_ranges(const DtlsEngine& e) noexcept;
        SGCL_API static uint16_t next_expected(const DtlsEngine& e) noexcept;

        // The record numbers waiting for the next ACK (1.3)
        SGCL_API static size_t acks_pending(const DtlsEngine& e) noexcept;

        // The elements the flight, its records and the records to acknowledge have room for: 0 once wipe() gave
        // their blocks back (DtlsEngine.TheEndGivesBackTheFlightAndTheAckList)
        SGCL_API static size_t flight_capacity(const DtlsEngine& e) noexcept;
        SGCL_API static size_t sent_capacity(const DtlsEngine& e) noexcept;
        SGCL_API static size_t acks_capacity(const DtlsEngine& e) noexcept;

        // The messages delivered to the machine in order: a test drains them without one
        SGCL_API static std::vector<std::vector<uint8_t>> take_complete(DtlsEngine& e);
    };
}
