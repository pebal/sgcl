//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The watch over a road of net that a secret passes (RULES 3.17, section 13
// point 3; package 1349): the road runs under the quarantine (freed_watch.h),
// which keeps every block of operator new freed on any thread and searches
// it at the end for each secret in every encoded form, and with the
// collector parked, so that the managed pages hold whatever the road wrote
// into them, the slots of objects it let go of included. Those pages are
// searched for every piece of every form of each secret, as the quarantine
// searches its blocks: twelve bytes of the secret in its bytes, its hex in
// both cases (24 characters), its base64 in both alphabets at each of the
// three alignments (16), its base32 at each of the five (19) and its UTF-16
// in both orders (24), so that a form cut by a line end (a key's PEM text,
// whose 64-character lines cut a P-256 scalar's base64 in PKCS #8) or a
// secret beside another (TLS 1.2's key heard with its IV) is still found.
// Then the collection the road's drops wait for runs, its sweep's frees
// still quarantined.
//
// The secrets are known in groups (an identity's key, the traffic secrets,
// the derived secrets of resumption): for the quarantine a group is the
// concatenation of its secrets, so that a watch holds more of them than its
// room of sixteen secrets (256 forms, sixteen a secret: freed_watch.cpp)
// would. The quarantine counts any piece of twelve bytes of a form, so a
// secret of twelve bytes or more of a group is found in a freed block as it
// is found alone, but for one limit: a secret of twelve bytes (a traffic IV)
// gives base64 at the alignments 1 and 2 fifteen whole characters and base32
// at 1, 2 and 4 eighteen, fewer than a piece, and its pieces in the group's
// text run into the secret beside it, so those forms of it alone are not
// found in a freed block (searched alone, each would be searched whole). The
// managed pages are searched secret by secret, a form shorter than its piece
// searched whole: there no such limit. A watch past sixteen groups or 4096
// bytes fails, never searches less. A secret made inside the road (a
// traffic secret, a ticket key) is heard through the TLS layer's probe
// (src/net/tls/detail/record.h's ZeroingProbe), or read by the road from the
// object that made it, and named before the search. The managed pages are
// searched before the road as well, for the forms of the secrets known then:
// a form found there before the road (another test's text of the same
// secret, left in a slot) is named apart, as another test's leftover, and
// still counted, so that the verdict is the same (package 1618).
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/collector.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/pem.h>
#include <sgcl/net/tls.h>
#include <src/net/tls/detail/record.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/types.h>
#include <src/net/tls_state.h>
#include <tests/crypto/freed_watch.h>
#include <tests/expected_access.h>
#include <tests/managed_scan.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace secret_watch {
    using namespace sgcl;

    // The forms of a secret the managed pages are searched for (package
    // 1607): every one by default; a secret named with fewer is searched
    // in a freed block in every form all the same (the quarantine's forms
    // are fixed), and the forms left out of the managed search are those
    // a place the rules leave out holds by design, named at the call with
    // the reason (add_outside): a received head's field (DESIGN 1406: a
    // bearer token, an SSE-C key's base64, a session token as a server
    // read them), or a public string of the API that is no secret form
    enum Form : unsigned {
        FormBytes = 1,
        FormHex = 2,
        FormBase64 = 4,   // both alphabets, every alignment
        FormBase32 = 8,
        FormUtf16 = 16,
        AllForms = 31,
    };

    // The secrets of one watch, on the stack (no block of operator new,
    // which the quarantine would see), in named groups
    class Known {
    public:
        static constexpr size_t MaxGroups = 16;   // the quarantine's forms: 256, sixteen a secret
        static constexpr size_t MaxBytes = 4096;  // the quarantine's secrets' bytes in all
        static constexpr size_t MaxParts = 256;
        static constexpr size_t MinPart = 12;     // the quarantine's piece of a form: twelve bytes of the secret

        Known() = default;
        Known(const Known&) = delete;
        Known& operator=(const Known&) = delete;

        ~Known() {
            crypto::detail::secure_zero(_parts_bytes, sizeof _parts_bytes);
            crypto::detail::secure_zero(_group_bytes, sizeof _group_bytes);
        }

        // A secret of the group searched in a freed block in every form
        // and in the managed pages in every form but those of `outside`,
        // which a place the rules leave out holds by design: `why` names
        // that place at the call, where a reader of the case sees it
        void add_outside(const char* group, const void* p, size_t n, unsigned outside, const char* why) noexcept {
            (void)why;
            add(group, p, n);
            for (size_t i = 0; i < _part_count; ++i) {
                if (_parts[i].n == n && std::memcmp(_parts_bytes + _parts[i].at, p, n) == 0) {
                    _parts[i].managed &= ~outside;
                }
            }
        }

        void add_outside(const char* group, std::string_view s, unsigned outside, const char* why) noexcept {
            add_outside(group, s.data(), s.size(), outside, why);
        }

        // A secret of the group (made at its first secret); one held
        // already, in any group, is not added again (both ends of a
        // connection install the same traffic secrets)
        void add(const char* group, const void* p, size_t n) noexcept {
            const auto* b = static_cast<const unsigned char*>(p);
            if (n < MinPart) {
                ADD_FAILURE() << group << ": a secret of " << n << " bytes, under the twelve of a piece";
                return;
            }
            for (size_t i = 0; i < _part_count; ++i) {
                if (_parts[i].n == n && std::memcmp(_parts_bytes + _parts[i].at, b, n) == 0) {
                    return;
                }
            }
            size_t g = 0;
            while (g < _group_count && std::strcmp(_groups[g].name, group) != 0) {
                ++g;
            }
            if (g == _group_count) {
                if (_group_count == MaxGroups) {
                    _over = true;
                    return;
                }
                _groups[_group_count++] = {group, 0, 0};
            }
            if (_part_count == MaxParts || _used + n > MaxBytes) {
                _over = true;
                return;
            }
            std::memcpy(_parts_bytes + _used, b, n);
            _parts[_part_count++] = {g, _used, n, AllForms};
            _used += n;
            _finished = false;
        }

        void add(const char* group, span<const byte> s) noexcept {
            add(group, s.data(), s.size());
        }

        void add(const char* group, std::string_view s) noexcept {
            add(group, s.data(), s.size());
        }

        // How many secrets the group holds (a control: what the road was
        // to hear, heard)
        size_t parts_of(const char* group) const noexcept {
            size_t n = 0;
            for (size_t i = 0; i < _part_count; ++i) {
                n += std::strcmp(_groups[_parts[i].group].name, group) == 0 ? 1 : 0;
            }
            return n;
        }

        bool over() const noexcept {
            return _over;
        }

        // The groups laid out whole, each its secrets one after another: the
        // quarantine's list
        void finish() noexcept {
            size_t at = 0;
            for (size_t g = 0; g < _group_count; ++g) {
                _groups[g].at = at;
                for (size_t i = 0; i < _part_count; ++i) {
                    if (_parts[i].group == g) {
                        std::memcpy(_group_bytes + at, _parts_bytes + _parts[i].at, _parts[i].n);
                        at += _parts[i].n;
                    }
                }
                _groups[g].n = at - _groups[g].at;
                _list[g] = {_group_bytes + _groups[g].at, _groups[g].n};
            }
            _finished = true;
        }

        const crypto_test::quarantine_secret* list() noexcept {
            if (!_finished) {
                finish();
            }
            return _list;
        }

        size_t count() const noexcept {
            return _group_count;
        }

        const char* group_name(size_t g) const noexcept {
            return g < _group_count ? _groups[g].name : "?";
        }

        // Every form of each secret, for the managed pages' search by pieces
        // (ManagedPieces): its bytes, hex in both cases, base64 and
        // base64url at each alignment, base32 at each, UTF-16 both ways (the
        // characters every bit of which is the secret's); each form made in
        // one block of its exact size, so that no block a growth freed holds
        // a piece of it
        void managed_forms(std::vector<managed_scan::bytes_t>& forms, std::vector<size_t>& piece, std::vector<std::string>& names) const {
            static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            static const char b64url[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
            static const char b32[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
            constexpr size_t PerPart = 1 + 2 + 6 + 5 + 2;
            forms.reserve(_part_count * PerPart);
            piece.reserve(_part_count * PerPart);
            names.reserve(_part_count * PerPart);
            for (size_t i = 0; i < _part_count; ++i) {
                const unsigned char* s = _parts_bytes + _parts[i].at;
                const size_t n = _parts[i].n;
                const std::string what = std::string(_groups[_parts[i].group].name) + " #" + std::to_string(i);
                const unsigned m = _parts[i].managed;
                auto add = [&](managed_scan::bytes_t f, size_t p, const char* form) {
                    piece.push_back(p < f.size() ? p : f.size());
                    forms.push_back(std::move(f));
                    names.push_back(what + " " + form);
                };
                if (m & FormBytes) {
                    add(managed_scan::bytes_t(s, s + n), 12, "bytes");
                }
                if (m & FormHex) {
                    add(hex(s, n, "0123456789abcdef"), 24, "hex");
                    add(hex(s, n, "0123456789ABCDEF"), 24, "HEX");
                }
                for (size_t lead = 0; lead < 3 && (m & FormBase64); ++lead) {
                    add(radix(s, n, lead, 6, b64), 16, "base64");
                    add(radix(s, n, lead, 6, b64url), 16, "base64url");
                }
                for (size_t lead = 0; lead < 5 && (m & FormBase32); ++lead) {
                    add(radix(s, n, lead, 5, b32), 19, "base32");
                }
                if (m & FormUtf16) {
                    add(utf16(s, n, true), 24, "utf16le");
                    add(utf16(s, n, false), 24, "utf16be");
                }
            }
        }

    private:
        static managed_scan::bytes_t hex(const unsigned char* s, size_t n, const char* digits) {
            managed_scan::bytes_t o(2 * n);
            for (size_t i = 0; i < n; ++i) {
                o[2 * i] = uint8_t(digits[s[i] >> 4]);
                o[2 * i + 1] = uint8_t(digits[s[i] & 15]);
            }
            return o;
        }

        // base64 (width 6) or base32 (width 5) of the secret as if `lead`
        // bytes stood before it: the characters all of whose bits are the
        // secret's (RFC 4648 4, 5, 6)
        static managed_scan::bytes_t radix(const unsigned char* s, size_t n, size_t lead, size_t width, const char* alphabet) {
            const size_t first = (8 * lead + width - 1) / width;
            const size_t last = 8 * (lead + n) / width;
            managed_scan::bytes_t o;
            o.reserve(last - first);   // one block: a grown one freed would hold a piece of the form
            for (size_t c = first; c < last; ++c) {
                unsigned v = 0;
                for (size_t b = 0; b < width; ++b) {
                    const size_t bit = width * c + b;
                    const size_t at = bit / 8;
                    const unsigned x = at < lead ? 0 : s[at - lead];
                    v = (v << 1) | ((x >> (7 - bit % 8)) & 1);
                }
                o.push_back(uint8_t(alphabet[v]));
            }
            return o;
        }

        static managed_scan::bytes_t utf16(const unsigned char* s, size_t n, bool little) {
            managed_scan::bytes_t o(2 * n);
            for (size_t i = 0; i < n; ++i) {
                o[2 * i + (little ? 0 : 1)] = s[i];
            }
            return o;
        }

        struct Group {
            const char* name;
            size_t at;
            size_t n;
        };

        struct Part {
            size_t group;
            size_t at;
            size_t n;
            unsigned managed;   // the forms of Form the managed pages are searched for
        };

        unsigned char _parts_bytes[MaxBytes] = {};
        unsigned char _group_bytes[MaxBytes] = {};
        Group _groups[MaxGroups] = {};
        Part _parts[MaxParts] = {};
        crypto_test::quarantine_secret _list[MaxGroups] = {};
        size_t _group_count = 0;
        size_t _part_count = 0;
        size_t _used = 0;
        bool _over = false;
        bool _finished = false;
    };

    // What the TLS layer's probe tells as it makes them: each traffic
    // secret installed (TLS 1.3, DTLS 1.3), with the key and the IV made of
    // it, and each derived secret (a resumption master secret, a ticket's
    // PSK, a ticket key, TLS 1.2's pre-master and master secrets, DTLS
    // 1.2's key blocks). Copied into static storage by the hooks, which run
    // on the handshakes' threads and allocate nothing
    struct Heard {
        struct Entry {
            unsigned char bytes[64];
            size_t n;
            const char* group;
        };

        static constexpr size_t Max = 512;
        inline static Entry entries[Max] = {};
        inline static size_t count = 0;
        inline static size_t dropped = 0;
        inline static std::atomic_flag lock = ATOMIC_FLAG_INIT;

        static void put(const char* group, const void* p, size_t n) noexcept {
            while (lock.test_and_set(std::memory_order_acquire)) {
            }
            if (count == Max || n > sizeof entries[0].bytes) {
                ++dropped;
            } else {
                std::memcpy(entries[count].bytes, p, n);
                entries[count].n = n;
                entries[count].group = group;
                ++count;
            }
            lock.clear(std::memory_order_release);
        }

        static void on_install(net::tls::detail::Cipher c, const net::tls::detail::Secret& s) noexcept {
            put("traffic secret", s.bytes, s.size);
            net::tls::detail::TrafficKeys keys;
            net::tls::detail::traffic_keys(net::tls::detail::hash_of(c), keys, s, net::tls::detail::key_size(c));
            put("traffic key", keys.key, keys.key_size);
            put("traffic iv", keys.iv, 12);
        }

        static void on_derived(const void* p, size_t n) noexcept {
            put("derived secret", p, n);
        }

        static void start() noexcept {
            while (lock.test_and_set(std::memory_order_acquire)) {
            }
            for (size_t i = 0; i < count; ++i) {
                crypto::detail::secure_zero(entries[i].bytes, sizeof entries[i].bytes);
            }
            count = 0;
            dropped = 0;
            lock.clear(std::memory_order_release);
            net::tls::detail::ZeroingProbe::installed.store(&on_install);
            net::tls::detail::ZeroingProbe::derived.store(&on_derived);
        }

        // The hooks off, what they heard named to the watch and zeroed here
        static void stop(Known& k) noexcept {
            net::tls::detail::ZeroingProbe::installed.store(nullptr);
            net::tls::detail::ZeroingProbe::derived.store(nullptr);
            while (lock.test_and_set(std::memory_order_acquire)) {
            }
            for (size_t i = 0; i < count; ++i) {
                k.add(entries[i].group, entries[i].bytes, entries[i].n);
                crypto::detail::secure_zero(entries[i].bytes, sizeof entries[i].bytes);
            }
            EXPECT_EQ(dropped, 0u) << "secrets the probe told past the hooks' room";
            count = 0;
            lock.clear(std::memory_order_release);
        }
    };

    struct Outcome {
        crypto_test::quarantine_result freed;
        size_t managed = 0;          // the forms of which a piece lies in the managed pages after the road
        size_t before = 0;           // of those, the forms found there before the road too
        std::string managed_found;   // which secret and form, the first few; those found before the road named apart
    };

    // The managed pages searched for every piece of every form (a window of
    // the form's piece size at each place), as the quarantine searches its
    // blocks: an index of the pieces by their first eight bytes, open
    // addressing in one table sized once; at each byte of the pages whose
    // value starts a piece, the slots of its eight bytes compared. Racy reads
    // as managed_scan's, hence SGCL_NO_SANITIZE and no memcmp
    class ManagedPieces {
    public:
        ManagedPieces() = default;
        ManagedPieces(const ManagedPieces&) = delete;
        ManagedPieces& operator=(const ManagedPieces&) = delete;

        ~ManagedPieces() {
            wipe();
        }

        // The forms of the watch's secrets made and indexed: every vector
        // reserved at its size first, so that no block freed by a growth
        // holds a piece (the quarantine is open while this runs)
        void make(const Known& known) {
            known.managed_forms(_forms, _piece, _names);
            size_t pieces = 0;
            for (size_t f = 0; f < _forms.size(); ++f) {
                pieces += _forms[f].size() - _piece[f] + 1;
            }
            size_t slots = 64;
            while (slots < 2 * pieces) {
                slots *= 2;
            }
            _slots.assign(slots, Slot{});
            _found.assign(_forms.size(), 0);
            for (size_t f = 0; f < _forms.size(); ++f) {
                for (size_t at = 0; at + _piece[f] <= _forms[f].size(); ++at) {
                    const uint64_t h = head(_forms[f].data() + at);
                    size_t i = mix(h) & (slots - 1);
                    while (_slots[i].form != Empty) {
                        i = (i + 1) & (slots - 1);
                    }
                    _slots[i] = {h, uint32_t(f), uint32_t(at)};
                    _starts[_forms[f][at]] = 1;
                }
            }
        }

        // The pages in use searched; how many forms have a piece there
        size_t search() {
            using sgcl::detail::Heap;
            const uintptr_t base = Heap::base();
            const size_t size = Heap::size();
            size_t run = 0;
            bool in_run = false;
            for (size_t off = 0; off < size; off += Heap::PageSize) {
                const bool used = Heap::page_of_checked(reinterpret_cast<const void*>(base + off)) != nullptr;
                if (used && !in_run) {
                    run = off;
                    in_run = true;
                } else if (!used && in_run) {
                    range(reinterpret_cast<const uint8_t*>(base + run), reinterpret_cast<const uint8_t*>(base + off));
                    in_run = false;
                }
            }
            if (in_run) {
                range(reinterpret_cast<const uint8_t*>(base + run), reinterpret_cast<const uint8_t*>(base + size));
            }
            size_t n = 0;
            for (uint8_t x : _found) {
                n += x;
            }
            return n;
        }

        // Whether the form of that name was found
        bool found(const std::string& name) const {
            for (size_t f = 0; f < _found.size(); ++f) {
                if (_found[f] && _names[f] == name) {
                    return true;
                }
            }
            return false;
        }

        // How many of the forms found were found by `before` too
        size_t found_by(const ManagedPieces& before) const {
            size_t n = 0;
            for (size_t f = 0; f < _found.size(); ++f) {
                n += _found[f] && before.found(_names[f]) ? 1 : 0;
            }
            return n;
        }

        // The first few forms found, named; those `before` found too (a
        // search before the road) named apart, as another test's leftover
        std::string found_names(size_t most, const ManagedPieces* before = nullptr) const {
            std::string road;
            std::string earlier;
            size_t n = 0;
            for (size_t f = 0; f < _found.size() && n < most; ++f) {
                if (_found[f]) {
                    std::string& to = before && before->found(_names[f]) ? earlier : road;
                    to += (to.empty() ? "" : ", ") + _names[f];
                    ++n;
                }
            }
            if (!earlier.empty()) {
                road += (road.empty() ? "" : "; ") + std::string("in managed memory before the road, another test's leftover: ") + earlier;
            }
            return road;
        }

        void wipe() noexcept {
            for (auto& f : _forms) {
                crypto::detail::secure_zero(f.data(), f.size());
            }
            if (!_slots.empty()) {
                crypto::detail::secure_zero(_slots.data(), _slots.size() * sizeof(Slot));
            }
        }

    private:
        static constexpr uint32_t Empty = UINT32_MAX;

        struct Slot {
            uint64_t head = 0;
            uint32_t form = Empty;
            uint32_t at = 0;
        };

        SGCL_NO_SANITIZE static uint64_t head(const uint8_t* p) noexcept {
            uint64_t h = 0;
            for (int i = 7; i >= 0; --i) {
                h = (h << 8) | p[i];
            }
            return h;
        }

        static size_t mix(uint64_t h) noexcept {
            h *= 0x9E3779B97F4A7C15ull;
            return size_t(h ^ (h >> 29));
        }

        SGCL_NO_SANITIZE void range(const uint8_t* from, const uint8_t* to) noexcept {
            const size_t mask = _slots.size() - 1;
            const Slot* const slots = _slots.data();
            for (const uint8_t* at = from; size_t(to - at) >= 8; ++at) {
                if (!_starts[*at]) {
                    continue;
                }
                const uint64_t h = head(at);
                for (size_t i = mix(h) & mask; slots[i].form != Empty; i = (i + 1) & mask) {
                    const Slot& sl = slots[i];
                    if (sl.head != h || _found[sl.form]) {
                        continue;
                    }
                    const size_t n = _piece[sl.form];
                    if (size_t(to - at) < n) {
                        continue;
                    }
                    const uint8_t* q = _forms[sl.form].data() + sl.at;
                    size_t j = 8;
                    while (j != n && at[j] == q[j]) {
                        ++j;
                    }
                    if (j == n) {
                        _found[sl.form] = 1;
                    }
                }
            }
        }

        std::vector<managed_scan::bytes_t> _forms;
        std::vector<size_t> _piece;
        std::vector<std::string> _names;
        std::vector<Slot> _slots;
        std::vector<uint8_t> _found;
        uint8_t _starts[256] = {};
    };

    // The road run under the watch: it makes, uses and closes (or drops, as
    // the type's page says a program does) what it watches, and names what
    // it learns. `probe`: the TLS layer's probe heard meanwhile
    template<class F>
    Outcome run(Known& known, bool probe, F&& road) {
        Outcome o;
        std::vector<managed_scan::bytes_t> none;   // managed_scan's whole patterns: the pieces' search replaces them
        ManagedPieces before;   // the forms of the secrets known before the road, searched before it
        ManagedPieces pieces;
        (void)managed_scan::found_after(none, [&] {
            before.make(known);   // made and searched outside the quarantine, the collector parked
            (void)before.search();
            crypto_test::begin_quarantine();
            if (probe) {
                Heard::start();
            }
            road();
            if (probe) {
                Heard::stop(known);
            }
            known.finish();
            pieces.make(known);
            o.managed = pieces.search();   // the collector still parked
        });
        // the collection the road's drops wait for: the sweep's frees still
        // in the quarantine
        collector::clear_stack();
        collector::force_collect(true);
        collector::force_collect(true);
        o.freed = crypto_test::end_quarantine(known.list(), known.count());
        o.before = pieces.found_by(before);
        o.managed_found = pieces.found_names(4, &before);
        pieces.wipe();
        before.wipe();
        return o;
    }

    inline void expect_clean(const char* what, Known& known, const Outcome& o) {
        EXPECT_FALSE(known.over()) << what << ": more secrets than the quarantine's room: a watch of its own for the rest";
        EXPECT_EQ(o.freed.with_secret, 0u) << what << ": " << o.freed.with_secret << " freed block(s) holding the "
                                           << known.group_name(o.freed.secret) << " as " << o.freed.form;
        EXPECT_EQ(o.freed.missed, 0u) << what << ": blocks freed past the quarantine's room, not searched";
        EXPECT_GT(o.freed.blocks, 0u) << what << ": no block freed: the road ran nothing";
        EXPECT_EQ(o.managed, 0u) << what << ": in managed memory: " << o.managed_found;
    }

    // --- keys and identities ----------------------------------------------

    // An EC private scalar (P-256, P-384, P-521) both ways it lies in
    // memory: big-endian (its DER) and as a key holds it (the bytes
    // reversed), from the key's SEC 1 DER (RFC 5915: version 1, then the
    // scalar's OCTET STRING of 32, 48 or 66 bytes)
    struct Scalar {
        unsigned char be[66] = {};
        unsigned char le[66] = {};
        size_t n = 0;

        Scalar() = default;
        Scalar(const Scalar&) = delete;
        Scalar& operator=(const Scalar&) = delete;

        template<class K>
        explicit Scalar(const K& k) {
            const crypto::secret_bytes der = k.to_sec1_der();
            read(der.as_span());
        }

        ~Scalar() {
            crypto::detail::secure_zero(be, sizeof be);
            crypto::detail::secure_zero(le, sizeof le);
        }

        void read(span<const byte> der) noexcept {
            const auto* p = reinterpret_cast<const unsigned char*>(der.data());
            static const unsigned char head[] = {0x02, 0x01, 0x01, 0x04};
            for (size_t i = 0; i + sizeof head + 1 <= der.size(); ++i) {
                const size_t size = p[i + sizeof head];
                if (std::memcmp(p + i, head, sizeof head) == 0 && (size == 32 || size == 48 || size == 66) &&
                    i + sizeof head + 1 + size <= der.size()) {
                    n = size;
                    std::memcpy(be, p + i + sizeof head + 1, n);
                    for (size_t j = 0; j < n; ++j) {
                        le[j] = be[n - 1 - j];
                    }
                    return;
                }
            }
            ADD_FAILURE() << "no EC private scalar in the DER";
        }

        void add_to(Known& k, const char* group) const noexcept {
            k.add(group, be, n);
            k.add(group, le, n);
        }
    };

    // The P-256 key of an identity the library made (a white box: the
    // identity's own key, read before its close)
    inline void add_identity_key(Known& k, const char* group, const net::tls::identity& id) {
        const auto& st = net::tls::detail::IdentityAccess::state(id);
        ASSERT_TRUE(st.key && st.key->p256) << group << ": not a P-256 identity";
        const crypto::secret_bytes der = st.key->p256->to_sec1_der();
        Scalar s;
        s.read(der.as_span());
        s.add_to(k, group);
    }

    // A CA of the test's own and leaves under it, made before any watch
    struct Pki {
        crypto::p256::private_key ca = crypto::p256::private_key::generate();
        crypto::x509::certificate root;
        crypto::x509::certificate_pool pool;

        Pki()
        : root(make_root(ca)) {
            pool.add(root);
        }

        struct Leaf {
            crypto::p256::private_key key = crypto::p256::private_key::generate();
            crypto::x509::chain chain;
            string chain_pem;
        };

        Leaf leaf(const char* name) const {
            Leaf l;
            crypto::x509::certificate_template t;
            t.dns_names = {string(name)};
            auto spki = l.key.public_key().to_pkix_der();
            l.chain = crypto::x509::chain{value_of(crypto::x509::create_certificate(t, spki.as_slice(), root, ca))};
            l.chain_pem = encoding::pem("CERTIFICATE", vector<byte>(l.chain[0].raw().begin(), l.chain[0].raw().end())).to_string();
            return l;
        }

    private:
        static crypto::x509::certificate make_root(const crypto::p256::private_key& k) {
            crypto::x509::certificate_template t;
            t.common_name = "secret watch root";
            t.is_ca = true;
            return value_of(crypto::x509::create_certificate(t, k));
        }
    };

    inline span<const byte> bytes_of(std::string_view s) noexcept {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }
}
