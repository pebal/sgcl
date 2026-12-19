//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/tls/detail/dtls.h: one DTLS association's
// handshake framing, flights, retransmission, ACKs, epochs and records
// (RFC 6347 §4.2, RFC 9147 §5, §7, §8)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/tls/detail/dtls.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/net/detail/deadline.h>
#include <src/net/tls/detail/dtls_record.h>
#include <src/net/tls/detail/handshake.h>
#include <src/net/tls/detail/messages.h>
#include <src/net/tls/detail/record.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/server_handshake.h>
#include <src/net/tls/detail/types.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::tls::detail {
    namespace {
        constexpr uint8_t CcsMarker = 0xFF;               // a flight's change_cipher_spec (1.2), among its messages
        constexpr size_t MaxRanges = 64;                  // a message's fragments kept as at most this many ranges
        constexpr uint16_t MaxAhead = 16;                 // messages buffered past the next expected
        constexpr size_t MaxBuffered = 512 * 1024;        // the bytes of the messages buffered
        constexpr size_t MaxRetransmissions = 10;         // a flight's sending again, then the association fails
        constexpr uint64_t KeyUpdateAt = uint64_t(1) << 23;   // the records under one 1.3 key before a KeyUpdate (§4.5.3's limits are 2^24.5 and past)
        constexpr uint64_t ForgeryLimit = uint64_t(1) << 36;  // records that do not open before the association ends (§4.5.3)

        uint32_t u24(const uint8_t* p) noexcept {
            return uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2];
        }

        void put24(uint8_t* p, uint32_t v) noexcept {
            p[0] = uint8_t(v >> 16);
            p[1] = uint8_t(v >> 8);
            p[2] = uint8_t(v);
        }

        // A set of ranges [s, e) kept sorted and merged, in place: the ranges
        // it touches or meets made one; false when adding one would make
        // more than MaxRanges (the set unchanged then)
        template<class Ranges>
        bool add_range(Ranges& r, uint32_t s, uint32_t e) {
            if (s >= e) {
                return true;
            }
            size_t i = 0;
            while (i < r.size() && r[i].second < s) {
                ++i;   // wholly before it
            }
            size_t j = i;
            while (j < r.size() && !(e < r[j].first)) {
                s = std::min(s, r[j].first);   // touches or meets it: merged
                e = std::max(e, r[j].second);
                ++j;
            }
            if (j == i) {
                if (r.size() + 1 > MaxRanges) {
                    return false;
                }
                r.insert(r.begin() + std::ptrdiff_t(i), std::pair<uint32_t, uint32_t>(s, e));
                return true;
            }
            r[i] = std::pair<uint32_t, uint32_t>(s, e);
            r.erase(r.begin() + std::ptrdiff_t(i + 1), r.begin() + std::ptrdiff_t(j));
            return true;
        }

        template<class Ranges>
        bool covers(const Ranges& r, uint32_t length) noexcept {
            return length == 0 ? !r.empty() : r.size() == 1 && r[0].first == 0 && r[0].second >= length;
        }
    }

    bool DtlsEngine::OutMessage::done() const noexcept {
        return covers(acked, uint32_t(body.size()));
    }

    DtlsEngine::OutMessage::~OutMessage() {
        crypto::detail::secure_zero(body.data(), body.size());
    }

    namespace {
        // A run of a message's bytes being reassembled: [front, front + size)
        // of its block, room kept before and after it so that bytes joined at
        // either end are written in place; the room doubles with the run and
        // never reaches past the message (its start, its declared length).
        // The block is counted plain memory, as the engine's _in (dtls.h)
        struct Run {
            sgcl::detail::CountedArray<uint8_t> block;
            uint32_t cap = 0;
            uint32_t front = 0;
            uint32_t size = 0;

            Run() = default;

            Run(const uint8_t* p, uint32_t n)
            : block(n), cap(n), size(n) {
                sgcl::detail::copy_bytes(block.data(), p, n);
            }

            Run(Run&& o) noexcept
            : block(std::move(o.block)), cap(o.cap), front(o.front), size(o.size) {
                o.cap = o.front = o.size = 0;
            }

            Run& operator=(Run&& o) noexcept {
                if (this != &o) {
                    wipe();
                    block = std::move(o.block);
                    cap = o.cap;
                    front = o.front;
                    size = o.size;
                    o.cap = o.front = o.size = 0;
                }
                return *this;
            }

            ~Run() {
                wipe();
            }

            uint8_t* data() noexcept {
                return block.data() + front;
            }

            const uint8_t* data() const noexcept {
                return block.data() + front;
            }

            void wipe() noexcept {
                if (!block.empty()) {
                    crypto::detail::secure_zero(block.data() + front, size);
                }
            }

            // The run moved to a block of `c` bytes, starting at `f` of it
            void place(uint32_t f, uint32_t c) {
                sgcl::detail::CountedArray<uint8_t> b(c);
                sgcl::detail::copy_bytes(b.data() + f, data(), size);
                wipe();
                block = std::move(b);
                cap = c;
                front = f;
            }

            // n bytes after the run, which starts at `at` of a message of `length` bytes
            void append(uint32_t at, uint32_t length, const uint8_t* p, uint32_t n) {
                if (cap - front - size < n) {
                    const uint32_t room = std::min<uint32_t>(std::max(n, size), length - at - size);
                    place(front, front + size + room);
                }
                sgcl::detail::copy_bytes(data() + size, p, n);
                size += n;
            }

            // n bytes before the run, which starts at `at` (n <= at)
            void prepend(uint32_t at, const uint8_t* p, uint32_t n) {
                if (front < n) {
                    const uint32_t room = std::min<uint32_t>(std::max(n, size), at);
                    place(room, room + size + (cap - front - size));
                }
                front -= n;
                size += n;
                sgcl::detail::copy_bytes(data(), p, n);
            }
        };
    }

    // A message being reassembled: the bytes that came as runs that do not
    // overlap (adjacent ones joined), at most MaxRanges of them; its memory
    // follows the bytes that came, not the length the header declares (RFC
    // 9147 §5.5; DESIGN 560). A fragment's bytes are written once into the
    // run they extend; a gap that joins two runs copies the shorter into the
    // longer, so no byte is copied more than log2(length) times and a run
    // grown from either end costs its bytes once (amortised by the room)
    struct DtlsEngine::InMessage {
        uint8_t type = 0;
        uint32_t length = 0;
        uint32_t have = 0;                                  // the bytes held
        bool seen = false;                                  // an empty message: whole once seen
        bool plain = false;                                 // a fragment of it came in a record without keys
        std::map<uint32_t, Run, std::less<uint32_t>, sgcl::detail::CountedAllocator<std::pair<const uint32_t, Run>>> pieces;   // by offset, at most MaxRanges, counted (dtls.h: _in)

        bool complete() const noexcept {
            return length == 0 ? seen : have == length;
        }

        size_t ranges() const noexcept {
            return pieces.size();
        }

        // [off, off + n) of p where no run holds it yet; false when that would make more than MaxRanges runs
        // (nothing kept then: the rest comes again). `added`: the bytes kept
        bool add(uint32_t off, const uint8_t* p, uint32_t n, size_t& added) {
            added = 0;
            if (length == 0) {
                seen = true;
                return true;
            }
            const uint32_t end = off + n;
            // the gaps of [off, end) between the runs
            std::pair<uint32_t, uint32_t> gaps_inline[4];
            std::vector<std::pair<uint32_t, uint32_t>> gaps_more;
            size_t gap_count = 0;
            auto add_gap = [&](uint32_t a, uint32_t b) {
                if (gap_count < 4) {
                    gaps_inline[gap_count] = {a, b};
                } else {
                    if (gaps_more.empty()) {
                        gaps_more.assign(gaps_inline, gaps_inline + 4);
                    }
                    gaps_more.emplace_back(a, b);
                }
                ++gap_count;
            };
            uint32_t at = off;
            auto it = pieces.upper_bound(off);
            if (it != pieces.begin()) {
                auto prev = std::prev(it);
                at = std::max<uint32_t>(at, prev->first + prev->second.size);
            }
            for (; at < end; ++it) {
                const uint32_t next = it == pieces.end() ? end : std::min<uint32_t>(end, it->first);
                if (next > at) {
                    add_gap(at, next);
                }
                if (it == pieces.end()) {
                    break;
                }
                at = std::max<uint32_t>(at, it->first + it->second.size);
            }
            if (gap_count == 0) {
                return true;
            }
            if (pieces.size() + gap_count > MaxRanges) {
                return false;   // the gaps may join runs, but a fragment that could make more than the bound is not kept
            }
            const std::pair<uint32_t, uint32_t>* gaps = gap_count <= 4 ? gaps_inline : gaps_more.data();
            for (size_t i = 0; i < gap_count; ++i) {
                const auto g = gaps[i];
                const uint8_t* q = p + (g.first - off);
                const uint32_t k = g.second - g.first;
                // the run that ends where the gap starts, and the one that starts where it ends
                auto right = pieces.find(g.second);
                auto left = pieces.end();
                auto after = pieces.upper_bound(g.first);
                if (after != pieces.begin()) {
                    auto prev = std::prev(after);
                    if (prev->first + prev->second.size == g.first) {
                        left = prev;
                    }
                }
                if (left != pieces.end() && right != pieces.end()) {
                    // both: the shorter copied into the longer
                    if (left->second.size >= right->second.size) {
                        left->second.append(left->first, length, q, k);
                        left->second.append(left->first, length, right->second.data(), right->second.size);
                        pieces.erase(right);
                    } else {
                        Run& r = right->second;
                        r.prepend(right->first, q, k);
                        r.prepend(g.first, left->second.data(), left->second.size);
                        Run joined = std::move(r);
                        pieces.erase(right);
                        left->second = std::move(joined);
                    }
                } else if (left != pieces.end()) {
                    left->second.append(left->first, length, q, k);
                } else if (right != pieces.end()) {
                    right->second.prepend(right->first, q, k);
                    auto node = pieces.extract(right);
                    node.key() = g.first;
                    pieces.insert(std::move(node));
                } else {
                    pieces.emplace(g.first, Run(q, k));
                }
                added += k;
                have += k;
            }
            return true;
        }

        InMessage() = default;
        InMessage(InMessage&&) = default;
        InMessage& operator=(InMessage&&) = default;
    };

    struct DtlsEngine::WriteEpoch {
        uint64_t epoch = 0;
        DtlsKeys keys;
        uint64_t next_seq = 0;
    };

    struct DtlsEngine::ReadEpoch {
        uint64_t epoch = 0;
        DtlsKeys keys;
        ReplayWindow window;
    };

    DtlsEngine::DtlsEngine(const ClientSettings& settings, const DtlsParams& p)
    : _p(p) {
        // The first hello's key shares: none of X25519MLKEM768 (its 1216 bytes
        // would cut the hello in two records, which a stateless server does
        // not read) unless the MTU holds it; the group stays offered
        // (supported_groups) for a server that asks for it by a
        // HelloRetryRequest
        ClientSettings s = settings;
        if (p.mtu < 2000) {
            vector<uint16_t> kept;
            for (uint16_t g : s.key_shares) {
                if (g != uint16_t(Group::x25519_mlkem768)) {
                    kept.push_back(g);
                }
            }
            for (size_t i = 0; kept.empty() && i < s.groups.size(); ++i) {
                if (s.groups[i] != uint16_t(Group::x25519_mlkem768)) {
                    kept.push_back(s.groups[i]);
                }
            }
            if (!kept.empty()) {
                s.key_shares = kept;   // else the hybrid alone: the hello goes in fragments (a listener gathers them)
            }
        }
        _client.emplace(s);
        _dtls13_possible = settings.tls13;
        _dtls12_possible = settings.tls12;
        _init();
    }

    DtlsEngine::DtlsEngine(const ServerSettings& settings, const DtlsParams& p)
    : _p(p) {
        _server.emplace(settings);
        _dtls13_possible = settings.tls13;
        _dtls12_possible = settings.tls12;
        _init();
    }

    DtlsEngine::~DtlsEngine() {
        for (auto& d : out) {
            crypto::detail::secure_zero(d.data(), d.size());
        }
        for (auto& m : app) {
            crypto::detail::secure_zero(m.data(), m.size());
        }
    }

    void DtlsEngine::_init() {
        if (_p.mtu < 256) {
            _p.mtu = 256;
        }
        if (_p.retransmit <= 0) {
            _p.retransmit = 1000000000;
        }
        _writes.push_back(std::make_unique<WriteEpoch>());
        _reads.push_back(std::make_unique<ReadEpoch>());
    }

    uint16_t DtlsEngine::version() const noexcept {
        if (_client) {
            return _client->hello_received() ? _client->result().version : 0;
        }
        return _server->result().version;
    }

    const ClientResult& DtlsEngine::client_result() const noexcept {
        return _client->result();
    }

    void DtlsEngine::let_go_result_bytes() noexcept {
        if (_client) {
            _client->let_go_result_bytes();
        }
    }

    const ServerResult& DtlsEngine::server_result() const noexcept {
        return _server->result();
    }

    crypto::x509::reason DtlsEngine::verify_reason() const noexcept {
        return _client ? _client->verify_reason() : _server->verify_reason();
    }

    ExportAnswer DtlsEngine::export_keying_material(string_view label, span<const byte> context, span<byte> out) const noexcept {
        DtlsLabels labels;
        return _client ? _client->export_keying_material(label, context, out) : _server->export_keying_material(label, context, out);
    }

    uint64_t DtlsEngine::write_epoch() const noexcept {
        if (_writes.empty()) {
            return _ended_write_epoch;   // given back by wipe()
        }
        return _writes.back()->epoch;
    }

    uint64_t DtlsEngine::read_epoch() const noexcept {
        if (_reads.empty()) {
            return _ended_read_epoch;   // given back by wipe()
        }
        uint64_t e = 0;
        for (auto& r : _reads) {
            e = std::max(e, r->epoch);
        }
        return e;
    }

    bool DtlsEngine::_handshake_done() const noexcept {
        return _status != DtlsStatus::handshaking;
    }

    // A handshake message of `type` taken from a record without keys: DTLS
    // 1.2's handshake up to the peer's ChangeCipherSpec (its Finished, and
    // all after, under keys: RFC 6347 §4.1); DTLS 1.3's hellos alone, the
    // ClientHello, ServerHello and HelloRetryRequest (RFC 9147 §5, §6),
    // before the handshake keys are read. Never a KeyUpdate (1.3's, always
    // protected); nothing once the clear has ended
    bool DtlsEngine::_plain_takes(uint8_t type) const noexcept {
        if (_plain_over || type == uint8_t(HandshakeType::key_update)) {
            return false;
        }
        const uint16_t v = version();
        if (v == Tls12 || (v == 0 && _dtls12_possible)) {
            return true;
        }
        return _server ? type == uint8_t(HandshakeType::client_hello) : type == uint8_t(HandshakeType::server_hello);
    }

    // The handshake keys read (1.3) or the peer's ChangeCipherSpec taken
    // (1.2): no handshake message from a record without keys any more, and
    // what such records left buffered dropped (the messages to come are the
    // protected ones; the machine has taken every one of the clear before)
    void DtlsEngine::_end_plain() {
        if (_plain_over) {
            return;
        }
        _plain_over = true;
        for (auto it = _in.begin(); it != _in.end();) {
            if (it->second.plain) {
                _in_bytes -= std::min<size_t>(_in_bytes, it->second.have);
                it = _in.erase(it);
            } else {
                ++it;
            }
        }
        _drop_plain_epoch();
    }

    // Epoch 0 dropped from the read epochs once nothing of it is taken: no
    // handshake in the clear, and the peer writes protected (a plaintext
    // alert is anyone's then)
    void DtlsEngine::_drop_plain_epoch() {
        if (_plain_over && _peer_protected && !_reads.empty() && _reads.front()->epoch == 0 && !_reads.front()->keys.installed()) {
            _reads.erase(_reads.begin());
        }
    }

    DtlsEngine::WriteEpoch& DtlsEngine::_current_write() {
        return *_writes.back();
    }

    DtlsEngine::WriteEpoch* DtlsEngine::_write_of(uint64_t epoch) {
        for (auto& w : _writes) {
            if (w->epoch == epoch) {
                return w.get();
            }
        }
        return nullptr;
    }

    DtlsEngine::ReadEpoch* DtlsEngine::_read_of(uint64_t epoch) {
        for (auto& r : _reads) {
            if (r->epoch == epoch) {
                return r.get();
            }
        }
        return nullptr;
    }

    size_t DtlsEngine::_overhead(const WriteEpoch& w) const noexcept {
        if (!w.keys.installed()) {
            return DtlsHeader12;
        }
        if (w.keys.tls12()) {
            return DtlsHeader12 + w.keys.overhead12();
        }
        return 5 + 1 + TagSize;
    }

    size_t DtlsEngine::max_message() const noexcept {
        if (_writes.empty()) {
            return _ended_max_message;   // given back by wipe()
        }
        const WriteEpoch& w = *_writes.back();
        const size_t over = w.keys.installed() ? _overhead(w) : DtlsHeader12 + 8 + TagSize;
        return std::min(_p.mtu > over ? _p.mtu - over : size_t(0), MaxPlaintext);
    }

    const Step& DtlsEngine::_feed(const Bytes& message, uint16_t seq) {
        DtlsLabels labels;
        if (_client) {
            _client->set_dtls_seq(seq);
            return _client->feed(message);
        }
        _server->set_dtls_seq(seq);
        return _server->feed(message);
    }

    // --- records out ------------------------------------------------------------

    bool DtlsEngine::_record(WriteEpoch& w, uint8_t type, const uint8_t* p, size_t n, std::vector<uint8_t>& d) {
        if (w.next_seq > DtlsMaxSequence) {
            // rules-lint: ok 3 calls at most: _fail marks the engine failed before it seals its alert, a _fail of a failed engine returns at once, and the _fail _record makes sends nothing
            _fail(Alert{AlertDescription::internal_error, 0, "the record sequence numbers of an epoch are exhausted"}, false);
            return false;
        }
        const uint64_t seq = w.next_seq++;
        const size_t at = d.size();
        if (!w.keys.installed()) {
            d.resize(at + DtlsHeader12 + n);
            dtls_header12(d.data() + at, type, Dtls12, uint16_t(w.epoch), seq, n);
            sgcl::detail::copy_bytes(d.data() + at + DtlsHeader12, p, n);
            return true;
        }
        if (w.keys.tls12()) {
            d.resize(at + DtlsHeader12 + w.keys.overhead12() + n);
            w.keys.seal12(type, uint16_t(w.epoch), seq, p, n, d.data() + at);
            return true;
        }
        d.resize(at + 5 + n + 1 + TagSize);
        w.keys.seal13(type, w.epoch, seq, p, n, nullptr, 0, 0, d.data() + at);
        return true;
    }

    void DtlsEngine::_flush(std::vector<uint8_t>& d) {
        if (!d.empty()) {
            out.push_back(std::move(d));
            d = std::vector<uint8_t>();
        }
    }

    // The flight into datagrams of at most the MTU: each message cut into
    // fragments of one record each (1.3's ACKs name records: one fragment a
    // record keeps them exact); `unacked_only`, the fragments no ACK named
    void DtlsEngine::_send_flight(bool unacked_only) {
        std::vector<uint8_t> d;
        std::vector<uint8_t> payload;
        const bool tls13 = version() == Tls13 || (version() == 0 && _dtls13_possible);
        for (size_t i = 0; i < _flight.size(); ++i) {
            OutMessage& m = _flight[i];
            WriteEpoch* w = _write_of(m.epoch);
            if (!w) {
                continue;
            }
            if (m.type == CcsMarker) {
                const uint8_t one = 1;
                if (d.size() + _overhead(*w) + 1 > _p.mtu) {
                    _flush(d);
                }
                if (!_record(*w, uint8_t(ContentType::change_cipher_spec), &one, 1, d)) {
                    return;
                }
                continue;
            }
            const uint32_t length = uint32_t(m.body.size());
            std::vector<std::pair<uint32_t, uint32_t>> parts;
            if (unacked_only && !m.acked.empty()) {
                uint32_t at = 0;
                for (auto a : m.acked) {
                    if (a.first > at) {
                        parts.emplace_back(at, a.first);
                    }
                    at = std::max(at, a.second);
                }
                if (at < length) {
                    parts.emplace_back(at, length);
                }
            } else {
                parts.emplace_back(0, length);
            }
            for (auto part : parts) {
                uint32_t off = part.first;
                do {
                    const size_t over = _overhead(*w) + 12;
                    if (!d.empty() && d.size() + over + 1 > _p.mtu) {
                        _flush(d);
                    }
                    const size_t room = _p.mtu > d.size() + over ? _p.mtu - d.size() - over : 1;
                    const uint32_t take = uint32_t(std::min<size_t>(part.second - off, room));
                    payload.resize(12 + take);
                    payload[0] = m.type;
                    put24(&payload[1], length);
                    payload[4] = uint8_t(m.seq >> 8);
                    payload[5] = uint8_t(m.seq);
                    put24(&payload[6], off);
                    put24(&payload[9], take);
                    if (take) {
                        sgcl::detail::copy_bytes(payload.data() + 12, m.body.data() + off, take);
                    }
                    const uint64_t record_seq = w->next_seq;
                    if (!_record(*w, uint8_t(ContentType::handshake), payload.data(), payload.size(), d)) {
                        crypto::detail::secure_zero(payload.data(), payload.size());
                        return;
                    }
                    if (tls13) {
                        _sent.push_back(SentRecord{w->epoch, record_seq, i, off, take});
                    }
                    off += take;
                } while (off < part.second);
            }
        }
        crypto::detail::secure_zero(payload.data(), payload.size());
        _flush(d);
    }

    void DtlsEngine::_arm(int64_t now, bool reset) {
        if (reset) {
            _wait = _p.retransmit;
            _retransmissions = 0;
        }
        _deadline = net::detail::deadline_after(now, _wait);   // a wait of duration::max(): never sent again
        if (_deadline == 0) {
            _deadline = 1;
        }
    }

    void DtlsEngine::_fail(const Alert& a, bool send) {
        if (_status == DtlsStatus::failed) {
            return;
        }
        _alert = a;
        _status = DtlsStatus::failed;
        _deadline = 0;
        if (send && !_closed_write && !_wiped) {   // after wipe() no epoch to seal under (DESIGN 1423)
            const uint8_t bytes[2] = {uint8_t(a.fatal() ? 2 : 1), uint8_t(a.description)};
            std::vector<uint8_t> d;
            // rules-lint: ok 3 calls at most: _fail marks the engine failed before it seals its alert, a _fail of a failed engine returns at once, and the _fail _record makes sends nothing
            if (_record(_current_write(), uint8_t(ContentType::alert), bytes, 2, d)) {
                _flush(d);
            }
            _closed_write = true;
        }
    }

    // --- the machine's steps ----------------------------------------------------

    void DtlsEngine::_run(const Step& step, bool) {
        bool wrote = false;
        bool post = false;
        for (const Action& a : step.actions) {
            if (_status == DtlsStatus::failed) {
                return;
            }
            switch (a.kind) {
            case Action::Kind::send: {
                const Bytes b = step.bytes(a);
                const uint8_t* p = reinterpret_cast<const uint8_t*>(b.data());
                size_t at = 0;
                while (b.size() - at >= 4) {
                    const uint32_t len = u24(p + at + 1);
                    if (b.size() - at - 4 < len) {
                        break;
                    }
                    if (_new_flight) {
                        _flight.clear();
                        _sent.clear();
                        _new_flight = false;
                        _final_flight12 = false;
                    }
                    if (_client && p[at] == uint8_t(HandshakeType::client_hello) && !_in.empty()) {
                        // a client's hello again (after a HelloVerifyRequest or a HelloRetryRequest): an answer to it
                        // cannot have come yet, so what is buffered past the answer just taken is another
                        // handshake's (a stale one's flight to this address) and dropped
                        _in.clear();
                        _in_bytes = 0;
                    }
                    OutMessage m;
                    m.type = p[at];
                    m.seq = _out_seq++;
                    m.epoch = _current_write().epoch;
                    m.body.assign(p + at + 4, p + at + 4 + len);
                    m.post = _server && version() == Tls13 && m.type == uint8_t(HandshakeType::new_session_ticket);
                    post |= m.post;
                    _flight.push_back(std::move(m));
                    wrote = true;
                    at += 4 + len;
                }
                break;
            }
            case Action::Kind::change_cipher_spec: {
                if (_new_flight) {
                    _flight.clear();
                    _sent.clear();
                    _new_flight = false;
                    _final_flight12 = false;
                }
                OutMessage m;
                m.type = CcsMarker;
                m.epoch = _current_write().epoch;
                _flight.push_back(std::move(m));
                wrote = true;
                break;
            }
            case Action::Kind::install_write: {
                auto w = std::make_unique<WriteEpoch>();
                _cipher = a.cipher;
                if (a.tls12) {
                    w->epoch = 1;
                    w->keys.install12(a.cipher, a.secret);
                } else {
                    DtlsLabels labels;
                    w->epoch = a.epoch == Epoch::handshake ? 2 : 3;
                    w->keys.install13(a.cipher, a.secret);
                }
                _writes.push_back(std::move(w));
                break;
            }
            case Action::Kind::install_read: {
                auto r = std::make_unique<ReadEpoch>();
                if (a.tls12) {
                    r->epoch = 1;
                    r->keys.install12(a.cipher, a.secret);
                } else {
                    DtlsLabels labels;
                    r->epoch = a.epoch == Epoch::handshake ? 2 : 3;
                    r->keys.install13(a.cipher, a.secret);
                }
                _reads.push_back(std::move(r));
                _end_plain();
                break;
            }
            case Action::Kind::established:
                if (_status == DtlsStatus::handshaking) {
                    _status = DtlsStatus::established;
                }
                break;
            case Action::Kind::alert:
                _fail(Alert{a.alert, 0, a.what}, true);
                return;
            case Action::Kind::new_ticket:
                if (on_ticket) {
                    on_ticket(step, a);
                }
                break;
            case Action::Kind::update_read:
            case Action::Kind::update_write:
            case Action::Kind::skip_early_data:
                break;
            }
        }
        if (wrote) {
            _send_flight(false);
            // DTLS 1.2's last flight (the side that is established by sending
            // it) is sent again only when the peer's last flight comes again
            _final_flight12 = version() == Tls12 && _status == DtlsStatus::established;
            _flight_timed = !_final_flight12;
            if (!post && _status == DtlsStatus::handshaking) {
                _to_ack.clear();   // the response acknowledges the peer's flight
            }
            if (_flight_timed) {
                _arm(_now, true);
            } else {
                _deadline = 0;
            }
        }
    }

    // --- the inputs -------------------------------------------------------------

    void DtlsEngine::start(int64_t now) {
        _now = now;
        if (!_client) {
            return;
        }
        const Step* step;
        {
            DtlsLabels labels;
            step = &_client->start();
        }
        _run(*step, false);
        _settle();
    }

    bool DtlsEngine::first_datagram(const uint8_t* p, size_t n, int64_t now) {
        _now = now;
        if (!_server) {
            return false;
        }
        size_t at = 0;
        DtlsRecord r;
        if (!dtls_next_record(p, n, at, 0, r) || r.form != DtlsRecord::Form::plain || r.type != uint8_t(ContentType::handshake) || r.epoch != 0
            || r.body_size < 12) {
            return false;
        }
        const uint8_t* f = r.body;
        const uint32_t length = u24(f + 1);
        const uint16_t mseq = uint16_t(f[4] << 8 | f[5]);
        // the hello whole in one fragment: a stateless server reads no more of a peer it does not know
        if (f[0] != uint8_t(HandshakeType::client_hello) || u24(f + 6) != 0 || u24(f + 9) != length || r.body_size != 12 + size_t(length)
            || length > HandshakeAssembler::MaxMessage) {
            return false;
        }
        std::vector<uint8_t> message(4 + length);
        message[0] = f[0];
        put24(&message[1], length);
        sgcl::detail::copy_bytes(message.data() + 4, f + 12, length);
        _writes[0]->next_seq = r.seq;   // the reply's record number the hello's (RFC 6347 §4.2.1)
        _out_seq = mseq;
        _in_next = uint16_t(mseq + 1);
        const Step& step = _feed(bytes_of(message.data(), message.size()), mseq);
        crypto::detail::secure_zero(message.data(), message.size());
        if (_server->failed()) {
            // a hello refused before its peer proved its address: no answer (it may be anyone's), but for DTLS 1.3's
            // invalid cookie, answered with illegal_parameter in the clear, statelessly, the hello's record number
            // the alert's (RFC 9147 §5.1: the client starts again without a cookie); smaller than the hello it answers
            Alert alert{AlertDescription::handshake_failure, 0, "a first ClientHello refused"};
            for (const Action& a : step.actions) {
                if (a.kind == Action::Kind::alert) {
                    alert = Alert{a.alert, 0, a.what};
                }
            }
            _fail(alert, _server->alert_answered());
            _settle();
            return false;
        }
        _stateless = _server->stateless();
        _run(step, false);
        if (_stateless) {
            _deadline = 0;
        }
        _settle();
        return _status != DtlsStatus::failed;
    }

    void DtlsEngine::datagram(const uint8_t* p, size_t n, int64_t now) {
        _now = now;
        _resent_this_datagram = false;
        if (_status == DtlsStatus::failed || _reads_wiped || _wiped) {
            return;   // nothing read after the end (the peer's close_notify, a failure, wipe())
        }
        _records(p, n, false);
        if (_status != DtlsStatus::failed) {
            _deliver();
        }
        if (_status != DtlsStatus::failed && !_to_ack.empty() && _handshake_done()) {
            _send_ack();
        }
        _settle();
    }

    void DtlsEngine::timer(int64_t now) {
        _now = now;
        if (_deadline == 0 || now < _deadline || _status == DtlsStatus::failed || _wiped) {
            return;
        }
        if (_flight.empty() || !_flight_timed) {
            _deadline = 0;
            return;
        }
        if (++_retransmissions > MaxRetransmissions) {
            _fail(Alert{AlertDescription::internal_error, 0, "no answer to a flight sent again and again"}, false);
            _settle();
            return;
        }
        _send_flight(version() == Tls13);
        _wait = _wait >= _p.retransmit_max / 2 ? _p.retransmit_max : _wait * 2;   // min(2 wait, max), never overflowing
        _deadline = net::detail::deadline_after(now, _wait);
    }

    void DtlsEngine::stop_timer() noexcept {
        _deadline = 0;
        _flight_timed = false;
    }

    namespace {
        // The plaintext of the records a thread opens: one block of the
        // largest record's, kept by the thread (the engine's calls are
        // synchronous); a record's bytes wiped once it is read. A call that
        // comes while the block is in use (an engine's callback reaching
        // another engine) opens into a block of its own
        struct PlainScratch {
            std::unique_ptr<uint8_t[]> block;
            bool busy = false;
        };

        constinit thread_local PlainScratch plain_scratch;

        constexpr size_t PlainBlock = MaxCiphertext;

        struct PlainLease {
            uint8_t* data = nullptr;
            std::unique_ptr<uint8_t[]> own;
            bool leased = false;

            PlainLease() {
                PlainScratch& s = plain_scratch;
                if (!s.busy) {
                    if (!s.block) {
                        s.block.reset(new uint8_t[PlainBlock]);
                    }
                    s.busy = true;
                    leased = true;
                    data = s.block.get();
                } else {
                    own.reset(new uint8_t[PlainBlock]);
                    data = own.get();
                }
            }

            ~PlainLease() {
                if (leased) {
                    plain_scratch.busy = false;
                }
            }

            PlainLease(const PlainLease&) = delete;
            PlainLease& operator=(const PlainLease&) = delete;
        };
    }

    void DtlsEngine::_records(const uint8_t* p, size_t n, bool) {
        PlainLease lease;
        uint8_t* const plain = lease.data;
        size_t at = 0;
        DtlsRecord r;
        while (_status != DtlsStatus::failed && dtls_next_record(p, n, at, 0, r)) {
            if (r.form == DtlsRecord::Form::plain) {
                ReadEpoch* e = _read_of(r.epoch);
                if (!e) {
                    ++records_dropped;
                    continue;
                }
                if (!e->keys.installed()) {
                    // no replay window in the clear: a record there is anyone's, its number proves nothing (a far
                    // one would put the peer's own records behind the window); its messages are de-duplicated by
                    // message_seq, a ChangeCipherSpec by the machine's state
                    if (r.body_size > MaxPlaintext) {
                        ++records_dropped;
                        continue;
                    }
                    _content(r.type, r.epoch, r.seq, r.body, r.body_size, false);
                    _deliver();   // the messages so far to the machine: the keys of the next records may come of them
                    continue;
                }
                if (!e->keys.tls12() || r.body_size > MaxCiphertext || !e->window.fresh(r.seq)) {
                    ++records_dropped;
                    continue;
                }
                auto m = e->keys.open12(r.type, r.epoch, r.seq, r.body, r.body_size, plain);
                if (!m) {
                    crypto::detail::secure_zero(plain, r.body_size);
                    ++records_dropped;
                    if (++_forgeries >= ForgeryLimit) {
                        _fail(Alert{AlertDescription::bad_record_mac, 0, "too many records that do not open"}, true);
                    }
                    continue;
                }
                e->window.mark(r.seq);
                _peer_protected = true;
                _drop_plain_epoch();
                _content(r.type, r.epoch, r.seq, plain, *m, true);
                crypto::detail::secure_zero(plain, r.body_size);
                _deliver();
                continue;
            }
            if (r.form != DtlsRecord::Form::unified || r.body_size < 16 || r.body_size > MaxCiphertext) {
                ++records_dropped;
                continue;
            }
            // the epoch: the highest read epoch of these low bits (§4.2.2)
            ReadEpoch* e = nullptr;
            for (auto& x : _reads) {
                if (x->keys.installed() && !x->keys.tls12() && (x->epoch & 3) == r.epoch && (!e || x->epoch > e->epoch)) {
                    e = x.get();
                }
            }
            if (!e) {
                ++records_dropped;
                continue;
            }
            uint8_t mask[16];
            e->keys.sn_mask(r.body, mask);
            const uint64_t low = r.seq_bits == 16 ? (r.seq ^ (uint64_t(mask[0]) << 8 | mask[1])) : (r.seq ^ mask[0]);
            const uint64_t seq = dtls_sequence_of(low, r.seq_bits, e->window.any() ? e->window.top() + 1 : 0);
            if (!e->window.fresh(seq)) {
                ++records_dropped;
                continue;
            }
            uint8_t header[1 + DtlsMaxCid + 4];
            sgcl::detail::copy_bytes(header, r.header, r.header_size);
            const size_t seq_at = 1 + r.cid_size;
            if (r.seq_bits == 16) {
                header[seq_at] = uint8_t(low >> 8);
                header[seq_at + 1] = uint8_t(low);
            } else {
                header[seq_at] = uint8_t(low);
            }
            uint8_t type = 0;
            auto m = e->keys.open13(header, r.header_size, seq, r.body, r.body_size, plain, type);
            if (!m) {
                crypto::detail::secure_zero(plain, r.body_size);
                ++records_dropped;
                if (++_forgeries >= ForgeryLimit) {
                    _fail(Alert{AlertDescription::bad_record_mac, 0, "too many records that do not open"}, true);
                }
                continue;
            }
            e->window.mark(seq);
            _peer_protected = true;
            _drop_plain_epoch();
            const uint64_t epoch = e->epoch;
            // the read epochs before the one before this (§8: the old keys kept until the new ones open a record),
            // a server's handshake epoch kept for the client's final flight sent again
            if (epoch >= 4) {
                _reads.erase(std::remove_if(_reads.begin(), _reads.end(),
                                            [&](const std::unique_ptr<ReadEpoch>& x) { return x->epoch + 1 < epoch && !(x->epoch == 2 && _server); }),
                             _reads.end());
            }
            _content(type, epoch, seq, plain, *m, true);
            crypto::detail::secure_zero(plain, r.body_size);
            _deliver();
        }
    }

    void DtlsEngine::_content(uint8_t type, uint64_t epoch, uint64_t seq, const uint8_t* p, size_t n, bool protected_record) {
        switch (type) {
        case uint8_t(ContentType::handshake):
            _fragments(epoch, seq, p, n, protected_record);
            return;
        case uint8_t(ContentType::change_cipher_spec): {
            // DTLS 1.2's: the peer's next records under its new keys; one before
            // its time (a message before it lost) dropped, the peer sends it again
            if (n != 1 || p[0] != 1 || protected_record || _read_of(1)) {
                ++records_dropped;
                return;
            }
            const bool expected = _client ? _client->expects_ccs() : _server->expects_ccs();
            if (!expected) {
                ++records_dropped;
                return;
            }
            const Step* step;
            {
                DtlsLabels labels;
                step = _client ? &_client->change_cipher_spec() : &_server->change_cipher_spec();
            }
            _run(*step, false);
            return;
        }
        case uint8_t(ContentType::alert): {
            // an alert in the clear once the peer writes under keys is anyone's
            if (n != 2 || (!protected_record && _peer_protected)) {
                ++records_dropped;
                return;
            }
            const auto d = AlertDescription(p[1]);
            if (d == AlertDescription::close_notify) {
                if (_status == DtlsStatus::established) {
                    _status = DtlsStatus::closed;
                    _deadline = 0;
                } else if (_status == DtlsStatus::handshaking) {
                    _alert = Alert{d, 0, "the peer closed the association during its handshake"};
                    _peer_alert = true;
                    _status = DtlsStatus::failed;
                    _deadline = 0;
                }
                return;
            }
            if (p[0] == 2 || Alert{d}.fatal()) {
                if (_status == DtlsStatus::failed) {
                    return;
                }
                _alert = Alert{d, 0, "the peer's alert"};
                _peer_alert = true;
                _status = DtlsStatus::failed;
                _deadline = 0;
                {
                    DtlsLabels labels;
                    if (_client) {
                        _client->on_record_alert(*_alert);
                    } else {
                        _server->on_record_alert(*_alert);
                    }
                }
            }
            return;
        }
        case uint8_t(ContentType::application_data): {
            const uint16_t v = version();
            const bool app_epoch = v == Tls12 ? epoch >= 1 : epoch >= 3;
            if (!protected_record || !app_epoch || (_status != DtlsStatus::established && _status != DtlsStatus::closed)) {
                ++records_dropped;
                return;
            }
            if (_status == DtlsStatus::closed) {
                return;
            }
            if (app.size() >= _p.app_queue) {
                ++app_dropped;
                return;
            }
            app.emplace_back(p, p + n);
            return;
        }
        case DtlsAckType:
            if (!protected_record || version() != Tls13) {
                ++records_dropped;
                return;
            }
            _ack(p, n);
            return;
        default:
            ++records_dropped;
            return;
        }
    }

    void DtlsEngine::_fragments(uint64_t epoch, uint64_t record_seq, const uint8_t* p, size_t n, bool protected_record) {
        auto malformed = [&](AlertDescription d, const char* what) {
            if (protected_record) {
                _fail(Alert{d, 0, what}, true);
            } else {
                ++records_dropped;
            }
        };
        size_t at = 0;
        bool buffered = false, duplicate = false, refused = false;
        uint16_t dup_seq = 0;
        while (n - at >= 12) {
            const uint8_t* f = p + at;
            const uint8_t type = f[0];
            const uint32_t length = u24(f + 1);
            const uint16_t mseq = uint16_t(f[4] << 8 | f[5]);
            const uint32_t off = u24(f + 6);
            const uint32_t flen = u24(f + 9);
            if (n - at - 12 < flen) {
                malformed(AlertDescription::decode_error, "a handshake fragment past its record");
                return;
            }
            at += 12 + flen;
            const size_t limit = type == uint8_t(HandshakeType::certificate) ? HandshakeAssembler::MaxCertificate : HandshakeAssembler::MaxMessage;
            if (length > limit || off > length || flen > length - off) {
                malformed(AlertDescription::illegal_parameter, "a handshake fragment out of its message, or a message over its limit");
                return;
            }
            if (_server && !protected_record && type == uint8_t(HandshakeType::client_hello) && mseq < _in_next && _status == DtlsStatus::handshaking) {
                // a copy of the client's hello in the clear (it sends its last flight again: ours did not reach
                // it): answered with our flight (RFC 6347 §4.2.4, RFC 9147 §5.8.1) also once the hellos are
                // over in the clear (1.3: the handshake keys read), as a duplicate taken for nothing else; a
                // listener hands an engine only copies of the hello that started it (the same random)
                duplicate = true;
                dup_seq = std::max(dup_seq, mseq);
                continue;
            }
            if (!protected_record && (!_plain_takes(type) || (flen == 0 && length != 0))) {
                refused = true;   // anyone's: not where the version sends a message in the clear, or no bytes of one
                continue;
            }
            if (mseq < _in_next) {
                duplicate = true;
                dup_seq = std::max(dup_seq, mseq);
                continue;
            }
            if (mseq >= uint32_t(_in_next) + MaxAhead) {
                continue;   // too far ahead: the peer sends it again
            }
            auto it = _in.find(mseq);
            if (it == _in.end()) {
                if (_in_bytes + flen > MaxBuffered) {
                    continue;
                }
                InMessage m;
                m.type = type;
                m.length = length;
                it = _in.emplace(mseq, std::move(m)).first;
            } else if (it->second.type != type || it->second.length != length) {
                if (protected_record || !it->second.plain) {
                    malformed(AlertDescription::illegal_parameter, "fragments of one message that disagree on its type or length");
                    return;
                }
                // in the clear either may be anyone's: the message begun again from the later fragment, so that one
                // spoofed fragment never shuts the peer's own out (the peer's flight sent again completes it)
                _in_bytes -= std::min<size_t>(_in_bytes, it->second.have);
                InMessage fresh;
                fresh.type = type;
                fresh.length = length;
                it->second = std::move(fresh);
            }
            InMessage& m = it->second;
            if (m.complete()) {
                duplicate = true;
                dup_seq = std::max(dup_seq, mseq);
                continue;
            }
            // the bytes kept as they came: a declared length is trusted only as far as bytes arrived
            if (_in_bytes + flen > MaxBuffered) {
                continue;
            }
            size_t added = 0;
            if (!m.add(off, f + 12, flen, added)) {
                continue;   // more pieces than kept: the rest comes again
            }
            if (!protected_record) {
                if (added == 0 && m.length != 0) {
                    continue;   // in the clear, bytes already held: nothing changes
                }
                m.plain = true;
            }
            _in_bytes += added;
            buffered = true;
        }
        if (at != n) {
            malformed(AlertDescription::decode_error, "bytes past the last handshake fragment of a record");
            return;
        }
        if (refused && !buffered && !duplicate) {
            ++records_dropped;
        }
        if (protected_record && (buffered || duplicate) && (version() == Tls13 || (version() == 0 && _dtls13_possible))) {
            _note_ack(epoch, record_seq);
        }
        if (duplicate && !buffered && !_flight.empty() && !_resent_this_datagram && dup_seq >= _peer_flight_first && _now - _last_dup_resend >= _p.retransmit / 4) {
            // the peer sends its last flight again: ours did not reach it (RFC 6347 §4.2.4, RFC 9147 §5.8.1); once
            // per quarter of the first wait, so that two sides that both lost nothing do not answer each other's
            // copies for ever
            if (!(version() == Tls13 && _handshake_done())) {
                _resent_this_datagram = true;
                _last_dup_resend = _now;
                _send_flight(version() == Tls13);
            }
        }
    }

    void DtlsEngine::_deliver() {
        while (_status != DtlsStatus::failed) {
            auto it = _in.find(_in_next);
            if (it == _in.end() || !it->second.complete()) {
                return;
            }
            InMessage m = std::move(it->second);
            _in.erase(it);
            _in_bytes -= std::min<size_t>(_in_bytes, m.have);
            const uint16_t seq = _in_next++;
            std::vector<uint8_t> message(4 + m.length);
            message[0] = m.type;
            put24(&message[1], m.length);
            if (m.length) {
                sgcl::detail::copy_bytes(message.data() + 4, m.pieces.begin()->second.data(), m.length);
            }
            if (_status == DtlsStatus::handshaking) {
                // the peer's next flight: ours reached it (the implicit acknowledgement)
                if (!_new_flight) {
                    _peer_flight_first = seq;
                }
                _new_flight = true;
                if (!_flight.empty() && _flight_timed) {
                    _deadline = 0;
                    _flight_timed = false;
                }
            } else {
                const uint16_t v = version();
                if (m.plain) {
                    ++records_dropped;   // after the handshake nothing is taken from the clear (none is buffered: _end_plain)
                    crypto::detail::secure_zero(message.data(), message.size());
                    continue;
                }
                if (v == Tls13 && m.type == uint8_t(HandshakeType::key_update)) {
                    _peer_key_update(message.data() + 4, m.length);
                    crypto::detail::secure_zero(message.data(), message.size());
                    continue;
                }
                if (v != Tls13 || !_client || m.type != uint8_t(HandshakeType::new_session_ticket)) {
                    if (v == Tls12) {
                        crypto::detail::secure_zero(message.data(), message.size());
                        continue;   // a HelloRequest or a renegotiation's hello: no renegotiation (RFC 5746), passed over
                    }
                    _fail(Alert{AlertDescription::unexpected_message, 0, "a handshake message after the handshake that DTLS does not take"}, true);
                    return;
                }
            }
            const Step& step = _feed(bytes_of(message.data(), message.size()), seq);
            crypto::detail::secure_zero(message.data(), message.size());
            _run(step, _status != DtlsStatus::handshaking);
        }
    }

    // --- ACKs and KeyUpdate (1.3) -----------------------------------------------------

    // A record to acknowledge (RFC 9147 §7), kept in order and once: a copy of a record listed already adds nothing,
    // and the list holds at most twice the entries one ACK carries (mtu / 16 bounds an ACK's room whatever the
    // record's overhead), the oldest dropped when it would hold more, as _send_ack sends the newest first. Without
    // the bound a peer repeating a fragment in new records grew the list by 16 bytes a record for the whole handshake
    void DtlsEngine::_note_ack(uint64_t epoch, uint64_t seq) {
        const std::pair<uint64_t, uint64_t> r(epoch, seq);
        const size_t most = 2 * std::max<size_t>(1, _p.mtu / 16);
        auto it = std::lower_bound(_to_ack.begin(), _to_ack.end(), r);
        if ((it != _to_ack.end() && *it == r) || (it == _to_ack.begin() && _to_ack.size() >= most)) {
            return;   // listed already, or older than all of a full list
        }
        _to_ack.insert(it, r);
        if (_to_ack.size() > most) {
            _to_ack.erase(_to_ack.begin(), _to_ack.begin() + std::ptrdiff_t(_to_ack.size() - most / 2));   // the newest half kept: one drop per half
        }
    }

    void DtlsEngine::_send_ack() {
        // _to_ack is sorted and unique (_note_ack)
        WriteEpoch& w = _current_write();
        if (w.epoch < 2 || version() != Tls13 || _closed_write) {
            _to_ack.clear();
            return;
        }
        const size_t room = _p.mtu > _overhead(w) + 2 ? (_p.mtu - _overhead(w) - 2) / 16 : 0;
        // the newest first when they do not all fit (§7.1: favour what was not acknowledged yet)
        const size_t first = _to_ack.size() > room ? _to_ack.size() - room : 0;
        std::vector<uint8_t> body(2 + 16 * (_to_ack.size() - first));
        const size_t len = body.size() - 2;
        body[0] = uint8_t(len >> 8);
        body[1] = uint8_t(len);
        size_t at = 2;
        for (size_t i = first; i < _to_ack.size(); ++i) {
            for (int b = 0; b < 8; ++b) {
                body[at + b] = uint8_t(_to_ack[i].first >> (56 - 8 * b));
                body[at + 8 + b] = uint8_t(_to_ack[i].second >> (56 - 8 * b));
            }
            at += 16;
        }
        _to_ack.clear();
        std::vector<uint8_t> d;
        if (_record(w, DtlsAckType, body.data(), body.size(), d)) {
            _flush(d);
        }
    }

    void DtlsEngine::_ack(const uint8_t* p, size_t n) {
        if (n < 2 || size_t(p[0] << 8 | p[1]) != n - 2 || (n - 2) % 16 != 0) {
            _fail(Alert{AlertDescription::decode_error, 0, "an ACK that does not read"}, true);
            return;
        }
        bool any = false;
        for (size_t at = 2; at < n; at += 16) {
            uint64_t epoch = 0, seq = 0;
            for (int b = 0; b < 8; ++b) {
                epoch = epoch << 8 | p[at + b];
                seq = seq << 8 | p[at + 8 + b];
            }
            // only the records this side sent of its flight: an ACK of anything else changes nothing
            for (const SentRecord& s : _sent) {
                if (s.epoch == epoch && s.seq == seq && s.message < _flight.size()) {
                    OutMessage& m = _flight[s.message];
                    if (m.body.empty()) {
                        m.acked.assign(1, std::pair<uint32_t, uint32_t>(0, 0));   // an empty message: named once is whole
                    } else {
                        (void)add_range(m.acked, s.off, s.off + s.len);
                    }
                    any = true;
                }
            }
        }
        if (!any) {
            return;
        }
        // a KeyUpdate acknowledged whole: the new write keys now (§8), and only then
        for (OutMessage& m : _flight) {
            if (m.type == uint8_t(HandshakeType::key_update) && !m.switched && m.done()) {
                m.switched = true;
                _install_next_write();
                _key_update_out = false;
            }
        }
        bool all = !_flight.empty();
        for (const OutMessage& m : _flight) {
            all &= m.type == CcsMarker || m.done();
        }
        if (all) {
            _flight_done();
        }
    }

    void DtlsEngine::_flight_done() {
        _flight.clear();
        _sent.clear();
        _deadline = 0;
        _flight_timed = false;
        _new_flight = true;
        // the write epochs no flight sends under any more: the current one and the one before it kept
        while (_writes.size() > 2) {
            _writes.erase(_writes.begin());
        }
    }

    void DtlsEngine::_install_next_write() {
        WriteEpoch& cur = _current_write();
        auto w = std::make_unique<WriteEpoch>();
        w->epoch = cur.epoch + 1;
        {
            DtlsLabels labels;
            cur.keys.next13(w->keys);
        }
        _writes.push_back(std::move(w));
    }

    void DtlsEngine::_peer_key_update(const uint8_t* body, size_t n) {
        if (n != 1 || body[0] > 1) {
            _fail(Alert{AlertDescription::decode_error, 0, "a KeyUpdate that does not read"}, true);
            return;
        }
        ReadEpoch* top = nullptr;
        for (auto& r : _reads) {
            if (r->keys.installed() && !r->keys.tls12() && r->epoch >= 3 && (!top || r->epoch > top->epoch)) {
                top = r.get();
            }
        }
        if (!top) {
            _fail(Alert{AlertDescription::unexpected_message, 0, "a KeyUpdate before the application's keys"}, true);
            return;
        }
        if (!top->window.any()) {
            // §8: a KeyUpdate goes only once the last is acknowledged, and the peer writes under the keys of the
            // last from then on; one before any record of those keys came was sent too early: refused, so that
            // the read epochs are the current one and at most one ahead
            _fail(Alert{AlertDescription::unexpected_message, 0, "a KeyUpdate before the keys of the last one were used"}, true);
            return;
        }
        auto next = std::make_unique<ReadEpoch>();
        next->epoch = top->epoch + 1;
        {
            DtlsLabels labels;
            top->keys.next13(next->keys);
        }
        _reads.push_back(std::move(next));
        if (body[0] == 1 && !_key_update_out) {
            (void)key_update(false);
        }
    }

    bool DtlsEngine::key_update(bool request) {
        if (_wiped || version() != Tls13 || _status != DtlsStatus::established || _key_update_out || _closed_write) {
            return false;
        }
        if (_current_write().epoch >= DtlsMaxSequence) {
            return false;   // §8: the epoch never past 2^48 - 1
        }
        if (_new_flight || _flight.empty()) {
            _flight.clear();
            _sent.clear();
            _new_flight = false;
        }
        OutMessage m;
        m.type = uint8_t(HandshakeType::key_update);
        m.seq = _out_seq++;
        m.epoch = _current_write().epoch;
        m.body.assign(1, uint8_t(request ? 1 : 0));
        m.post = true;
        _flight.push_back(std::move(m));
        _key_update_out = true;
        _send_flight(true);
        _flight_timed = true;
        _arm(_now, true);
        return true;
    }

    // --- the application's ---------------------------------------------------------

    DtlsEngine::Seal DtlsEngine::seal(const uint8_t* p, size_t n) {
        if (_status != DtlsStatus::established || _closed_write || _wiped) {
            return Seal::not_ready;
        }
        if (n > max_message()) {
            return Seal::too_big;
        }
        WriteEpoch* w = &_current_write();
        if (version() == Tls13 && w->next_seq >= KeyUpdateAt && !_key_update_out) {
            (void)key_update(false);   // the keys near their limit (§4.5.3): a KeyUpdate goes; this record still under them
            w = _write_of(w->epoch);
        }
        std::vector<uint8_t> d;
        d.reserve(n + _overhead(*w));
        if (!_record(*w, uint8_t(ContentType::application_data), p, n, d)) {
            return Seal::not_ready;
        }
        _flush(d);
        return Seal::ok;
    }

    void DtlsEngine::close_notify() {
        if (_closed_write || _status == DtlsStatus::failed || _wiped) {
            return;
        }
        const uint8_t bytes[2] = {1, 0};
        std::vector<uint8_t> d;
        if (_record(_current_write(), uint8_t(ContentType::alert), bytes, 2, d)) {
            _flush(d);
        }
        _closed_write = true;
        _deadline = 0;
    }

    // --- the end of the work: the secrets zeroed (RULES 3.17) ---------------------
    //
    // The engine is touched only under its association's lock, so each end
    // zeroes at once: wipe() at the association's close and at the end of
    // its task; _settle() after a step that may have ended it (a failure
    // either way: everything; the peer's close_notify: the read side's keys
    // and the resumption secret, which serves only the tickets read)

    void DtlsEngine::wipe() noexcept {
        if (_wiped) {
            return;
        }
        _wipe_reads();
        for (auto& w : _writes) {
            w->keys.wipe();
        }
        if (_client) {   // the machine's: the exporter, the handshake's secrets, its last step's traffic secrets
            _client->wipe_exporter();
            _client->abandon();
            _client->release_step();
            _client->let_go_result_bytes();   // the server's OCSP response and retry configs, read by nobody now
            _client->let_go_settings();       // its settings' chains and lists: only the result is read after it (DESIGN 1423)
        } else {
            _server->wipe_exporter();
            _server->abandon();
            _server->release_step();
            _server->let_go_settings();
        }
        // nothing is read, sealed or sent after it: what the association kept
        // for its handshake and its flights given back now, not at the sweep
        // (dtls.h: the counted members); a run and a message zero their bytes
        // as they go
        _in.clear();
        _in_bytes = 0;
        sgcl::detail::CountedVector<OutMessage>().swap(_flight);
        sgcl::detail::CountedVector<SentRecord>().swap(_sent);
        sgcl::detail::CountedVector<std::pair<uint64_t, uint64_t>>().swap(_to_ack);
        // the epochs, their keys zeroed above: nothing seals or opens a
        // record after it (every entry tests _wiped), and the accessors
        // answer what they read as it ran. An epoch's keys are 2 448 B
        // (DtlsKeys: the AEAD's key and tables, the sn key); an association of
        // 1.3 zeroes 11 or 12 blocks at its end, both ends together (its epochs'
        // keys and a client's resumption secret, the largest 2 448 B), as
        // DtlsDroppedPlain.AnAssociationLetGoOfAfterItsHandshakeLeavesNoPlainMemory
        // prints (DESIGN 1423)
        _ended_write_epoch = write_epoch();
        _ended_read_epoch = read_epoch();
        _ended_max_message = max_message();
        std::vector<std::unique_ptr<WriteEpoch>>().swap(_writes);
        std::vector<std::unique_ptr<ReadEpoch>>().swap(_reads);
        _deadline = 0;
        _wiped = true;
    }

    void DtlsEngine::_wipe_reads() noexcept {
        if (_reads_wiped) {
            return;
        }
        for (auto& r : _reads) {
            r->keys.wipe();
        }
        if (_client) {
            _client->wipe_resumption();
        }
        _reads_wiped = true;
    }

    void DtlsEngine::_settle() noexcept {
        if (_status == DtlsStatus::failed) {
            wipe();
        } else if (_status == DtlsStatus::closed) {
            _wipe_reads();
        }
    }

    // --- the tests' way in -----------------------------------------------------------

    void DtlsEngineAccess::ack(DtlsEngine& e, const uint8_t* body, size_t n) {
        e._ack(body, n);
    }

    std::vector<std::pair<uint64_t, uint64_t>> DtlsEngineAccess::key_update_records(const DtlsEngine& e) {
        std::vector<std::pair<uint64_t, uint64_t>> out;
        for (const auto& s : e._sent) {
            if (s.message < e._flight.size() && e._flight[s.message].type == uint8_t(HandshakeType::key_update)) {
                out.emplace_back(s.epoch, s.seq);
            }
        }
        return out;
    }

    std::vector<std::pair<uint64_t, uint64_t>> DtlsEngineAccess::flight_records(const DtlsEngine& e) {
        std::vector<std::pair<uint64_t, uint64_t>> out;
        for (const auto& s : e._sent) {
            out.emplace_back(s.epoch, s.seq);
        }
        return out;
    }

    void DtlsEngineAccess::fragments(DtlsEngine& e, uint64_t epoch, uint64_t seq, const uint8_t* p, size_t n, bool protected_record) {
        e._fragments(epoch, seq, p, n, protected_record);
    }

    size_t DtlsEngineAccess::buffered_messages(const DtlsEngine& e) noexcept {
        return e._in.size();
    }

    size_t DtlsEngineAccess::buffered_bytes(const DtlsEngine& e) noexcept {
        return e._in_bytes;
    }

    size_t DtlsEngineAccess::widest_ranges(const DtlsEngine& e) noexcept {
        size_t w = 0;
        for (const auto& m : e._in) {
            w = std::max(w, m.second.ranges());
        }
        return w;
    }

    uint16_t DtlsEngineAccess::next_expected(const DtlsEngine& e) noexcept {
        return e._in_next;
    }

    size_t DtlsEngineAccess::acks_pending(const DtlsEngine& e) noexcept {
        return e._to_ack.size();
    }

    size_t DtlsEngineAccess::flight_capacity(const DtlsEngine& e) noexcept {
        return e._flight.capacity();
    }

    size_t DtlsEngineAccess::sent_capacity(const DtlsEngine& e) noexcept {
        return e._sent.capacity();
    }

    size_t DtlsEngineAccess::acks_capacity(const DtlsEngine& e) noexcept {
        return e._to_ack.capacity();
    }

    std::vector<std::vector<uint8_t>> DtlsEngineAccess::take_complete(DtlsEngine& e) {
        std::vector<std::vector<uint8_t>> out;
        for (;;) {
            auto it = e._in.find(e._in_next);
            if (it == e._in.end() || !it->second.complete()) {
                return out;
            }
            std::vector<uint8_t> m(4 + it->second.length);
            m[0] = it->second.type;
            put24(&m[1], it->second.length);
            if (it->second.length) {
                sgcl::detail::copy_bytes(m.data() + 4, it->second.pieces.begin()->second.data(), it->second.length);
            }
            e._in_bytes -= std::min<size_t>(e._in_bytes, it->second.have);
            e._in.erase(it);
            ++e._in_next;
            out.push_back(std::move(m));
        }
    }
}
