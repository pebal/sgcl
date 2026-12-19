//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the gate of a handle whose
// state holds keys and whose close() zeroes them while other threads may be
// using them (RULES 3.17: a holder outliving the use zeroes its secrets when
// its work ends; DESIGN 1001). The mechanism of tls's WipeGate (DESIGN 820
// point 2), which lives in net, with its count of uses striped: a use
// enters before it touches a key and leaves after; close() marks the end
// once; the zeroing is done exactly once, by whoever finds the end with no
// use (close() itself, or the last use leaving); a use that enters after
// the end touches nothing and answers as a closed state. close() never
// waits.
//
// The count is split over Stripes words, each on a cache line of its own,
// a thread entering through the stripe it was given at its first use
// (round robin): a handle shared by many threads costs each use one
// read-modify-write on a line few other threads write, where one word for
// all moved its line between the cores on every use (DESIGN 1001: a sealer
// shared by 16 threads ran 4x slower on one word). The ordering is Dekker's:
// a use writes its stripe, then reads the end word; close() writes the end
// word, then reads the stripes; all four seq_cst (pitfall 23), so a use
// that read "open" is seen by every scan after the end, and a use that
// entered after a scan read its stripe sees the end. The stripe a use
// entered is the one it leaves, wherever it leaves from. Size: (Stripes + 1)
// cache lines. sealer, openpgp::secret_key and pkcs12 hold it in their
// states (few objects; sealer's stream forms hold a use only while the data
// key is wrapped or unwrapped, openpgp's decrypt and decrypt_stream only
// while the session key packets are tried, a pkcs12 file's signing_key for
// one signature).
// jwk takes the per-thread form below (ThreadGate: a key one word, a
// thread one block), its uses being synchronous and nesting 2 deep at most
// (jwk's ==, which holds both keys and reads them directly).
//
// A destructor the collector runs (RULES 3.8) that uses a state dying in the
// same sweep finds it closed: enter() and close() start with the dying-state
// test (detail::dies_in_sweep of the gate, which lies in the state), so such
// a use touches nothing of the state, whose destructor may have run or may
// be running on another sweep thread; a state's destructor that lets its
// keys go ends the gate first (retire()) as well (DESIGN 1035). The handles
// reach the state for a use or a close through sgcl::detail::nonnull (the
// handle-target form of tracked_ptr.h, DESIGN 636), not operator* or ->,
// whose check in a build with assertions would stop such a use before the
// gate answers it.
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>         // SGCL_NOINLINE
#include <sgcl/core/detail/settings.h>   // config::cache_line_size
#include <sgcl/core/detail/thread.h>     // dies_in_sweep

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::detail {
    // The thread's stripe + 1; 0 before its first use (constinit and
    // trivially destructible: the read is a plain thread-local load, the
    // first use goes out of line to key_gate_stripe_first)
    extern constinit thread_local unsigned key_gate_stripe;

    SGCL_NOINLINE unsigned key_gate_stripe_first() noexcept;

    class KeyGate {
    public:
        // The count's stripes: 16, one a thread up to 16 threads using one
        // handle (DESIGN 1001: 8 lost at 16 threads, two threads a line)
        static constexpr unsigned Stripes = 16;

        // What enter() answers for a closed state
        static constexpr unsigned Shut = ~0u;

        KeyGate() noexcept = default;
        KeyGate(const KeyGate&) = delete;
        KeyGate& operator=(const KeyGate&) = delete;

        // The stripe entered (leave() follows with it): the keys may be
        // read; Shut: the state is closed (the use is undone; when it was
        // the last one it zeroes through wipe)
        template<class W>
        unsigned enter(W&& wipe) noexcept {
            if (sgcl::detail::dies_in_sweep(this)) [[unlikely]] {   // a sweep's destructor on a state dying with it: closed, nothing read
                return Shut;
            }
            unsigned s = key_gate_stripe;
            if (s == 0) [[unlikely]] {
                s = key_gate_stripe_first();
            }
            s -= 1;
            _count[s].n.fetch_add(1, std::memory_order_seq_cst);
            if (!(_end.load(std::memory_order_seq_cst) & Closed)) [[likely]] {
                return s;
            }
            leave(s, wipe);
            return Shut;
        }

        template<class W>
        void leave(unsigned s, W&& wipe) noexcept {
            _count[s].n.fetch_sub(1, std::memory_order_seq_cst);
            if (_end.load(std::memory_order_seq_cst) & Closed) [[unlikely]] {
                _try_wipe(wipe);
            }
        }

        // The end, marked once: zeroes at once when no use runs, else the
        // last use leaving does; a second call does nothing
        template<class W>
        void close(W&& wipe) noexcept {
            if (sgcl::detail::dies_in_sweep(this)) [[unlikely]] {   // its destructor lets the keys go
                return;
            }
            if (!(_end.fetch_or(Closed, std::memory_order_seq_cst) & Closed)) {
                _try_wipe(wipe);
            }
        }

        // The state's destructor (the sweep: no use runs, none can start
        // but from a destructor of the same sweep, which the dying test
        // answers): the end marked and the zeroing taken, so that the gate
        // answers closed to the end of the sweep
        void retire() noexcept {
            _end.store(Closed | Wiped, std::memory_order_seq_cst);
        }

    private:
        static constexpr uint32_t Closed = 1;
        static constexpr uint32_t Wiped = 2;

        // A word with the rest of its cache line: words of the gate lie a
        // line apart, the last one a line before what follows the gate
        struct Line {
            std::atomic<uint32_t> n{0};
            [[maybe_unused]] unsigned char _pad[sgcl::config::cache_line_size - sizeof(std::atomic<uint32_t>)] = {};
        };

        // the end word: read by every use, written once by close() and once
        // by the zeroing; the stripes after it, written by the uses
        std::atomic<uint32_t> _end{0};
        [[maybe_unused]] unsigned char _pad[sgcl::config::cache_line_size - sizeof(std::atomic<uint32_t>)] = {};
        Line _count[Stripes];

        // After the end: the zeroing, when no stripe counts a use and
        // nobody zeroed yet (the one CAS from Closed to Closed | Wiped)
        template<class W>
        void _try_wipe(W& wipe) noexcept {
            if (_end.load(std::memory_order_seq_cst) & Wiped) {
                return;
            }
            for (const Line& l : _count) {
                if (l.n.load(std::memory_order_seq_cst) != 0) {
                    return;   // that use's leave() scans again
                }
            }
            uint32_t e = Closed;
            if (_end.compare_exchange_strong(e, Closed | Wiped, std::memory_order_seq_cst)) {
                wipe();
            }
        }
    };

    // The per-thread form: a use is published in a block of its thread
    // rather than counted in the state, for a state whose every use is
    // synchronous on one thread and nests a few deep (a jwk: DESIGN 1001).
    // Each thread owns one block of Slots words on a cache line of its
    // own; a use stores the state's gate address in a free word of its
    // thread's block, then reads the state's end word; close() writes the
    // end word, then reads every block for the address; all four seq_cst
    // (pitfall 23). The blocks are plain memory, made at a thread's first
    // use and never freed, linked in one process-wide list; a block whose
    // thread ended is given to the next thread that needs one (a separate
    // thread_local with a destructor lets it go). A use after that
    // destructor (from another thread_local's destructor) borrows a block
    // for itself, given back when its last word clears: the blocks never
    // outnumber the threads using jwks at once. A word holds an address
    // only between its use's enter and leave, while the caller holds the
    // state; a scan compares it, never reads through it. The state pays one
    // word, a thread one block; no line is written by two threads
    struct UseBlock {
        static constexpr unsigned Slots = 8;   // the deepest nesting is 2 (jwk's ==)

        // a line before and after: the blocks are separate allocations, and
        // the padding keeps every other block's words and other data a line
        // away from these
        [[maybe_unused]] unsigned char _pad_before[sgcl::config::cache_line_size] = {};
        std::atomic<uintptr_t> slot[Slots] = {};
        UseBlock* next = nullptr;            // written before the block is linked, never after
        std::atomic<bool> owned{true};       // a thread holds it
        bool lent = false;                   // borrowed by a use after its thread's release: given back when its words clear (its thread alone)
        [[maybe_unused]] unsigned char _pad_after[sgcl::config::cache_line_size] = {};
    };

    extern constinit thread_local UseBlock* key_use_block;   // null before the thread's first use

    SGCL_NOINLINE UseBlock* key_use_block_first() noexcept;

    // A borrowed block's word cleared: the block given back when its last
    // word is clear (the slow path of a use after the thread's release)
    SGCL_NOINLINE void key_use_block_lent_leave(UseBlock* b) noexcept;

    // The process-wide list of blocks, newest first (exported: a test reads
    // it, tests/crypto/key_forms.cpp; RULES 5: a test hook has one
    // definition in the library, SGCL_API; DESIGN 1105)
    SGCL_API UseBlock* key_use_blocks() noexcept;

    // A word of the thread's block found free: never with all of them held
    // (the code nests 2 deep at most); a broken bound ends the program
    [[noreturn]] SGCL_NOINLINE void key_use_block_full() noexcept;

    class ThreadGate {
    public:
        static constexpr unsigned Shut = ~0u;

        ThreadGate() noexcept = default;
        ThreadGate(const ThreadGate&) = delete;
        ThreadGate& operator=(const ThreadGate&) = delete;

        template<class W>
        unsigned enter(W&& wipe) noexcept {
            if (sgcl::detail::dies_in_sweep(this)) [[unlikely]] {   // a sweep's destructor on a state dying with it: closed, nothing read
                return Shut;
            }
            UseBlock* b = key_use_block;
            if (!b) [[unlikely]] {
                b = key_use_block_first();
            }
            unsigned i = 0;
            while (b->slot[i].load(std::memory_order_relaxed) != 0) {   // only this thread writes its block
                if (++i == UseBlock::Slots) [[unlikely]] {
                    key_use_block_full();
                }
            }
            b->slot[i].store(_self(), std::memory_order_seq_cst);
            if (!(_end.load(std::memory_order_seq_cst) & Closed)) [[likely]] {
                return i;
            }
            leave(i, wipe);
            return Shut;
        }

        template<class W>
        void leave(unsigned i, W&& wipe) noexcept {
            UseBlock* b = key_use_block;
            b->slot[i].store(0, std::memory_order_seq_cst);
            if (_end.load(std::memory_order_seq_cst) & Closed) [[unlikely]] {
                _try_wipe(wipe);
            }
            if (b->lent) [[unlikely]] {
                key_use_block_lent_leave(b);
            }
        }

        template<class W>
        void close(W&& wipe) noexcept {
            if (sgcl::detail::dies_in_sweep(this)) [[unlikely]] {   // its destructor lets the keys go
                return;
            }
            if (!(_end.fetch_or(Closed, std::memory_order_seq_cst) & Closed)) {
                _try_wipe(wipe);
            }
        }

    private:
        static constexpr uint32_t Closed = 1;
        static constexpr uint32_t Wiped = 2;

        std::atomic<uint32_t> _end{0};

        uintptr_t _self() const noexcept {
            return reinterpret_cast<uintptr_t>(this);
        }

        template<class W>
        void _try_wipe(W& wipe) noexcept {
            if (_end.load(std::memory_order_seq_cst) & Wiped) {
                return;
            }
            const uintptr_t self = _self();
            for (const UseBlock* b = key_use_blocks(); b; b = b->next) {
                for (const auto& s : b->slot) {
                    if (s.load(std::memory_order_seq_cst) == self) {
                        return;   // that use's leave() scans again
                    }
                }
            }
            uint32_t e = Closed;
            if (_end.compare_exchange_strong(e, Closed | Wiped, std::memory_order_seq_cst)) {
                wipe();
            }
        }
    };

    // A use of a state S (a member KeyGate gate, a member void wipe()
    // noexcept; S const where the state's gate is mutable and its wipe()
    // const): entered in the constructor, left in the destructor; false
    // when the state is closed, then nothing of it is touched
    template<class S>
    class KeyUse {
    public:
        explicit KeyUse(S& s) noexcept
        : _s(&s)
        , _stripe(s.gate.enter([&s]() noexcept { s.wipe(); })) {
        }

        KeyUse(const KeyUse&) = delete;
        KeyUse& operator=(const KeyUse&) = delete;

        ~KeyUse() {
            if (_stripe != KeyGate::Shut) {
                S& s = *_s;
                s.gate.leave(_stripe, [&s]() noexcept { s.wipe(); });
            }
        }

        explicit operator bool() const noexcept {
            return _stripe != KeyGate::Shut;
        }

    private:
        S* _s;
        unsigned _stripe;
    };

    // The uses of several states at once: openpgp's decrypt and
    // decrypt_stream, over the keys given (a striped KeyGate each); never
    // over states of a ThreadGate, whose thread holds 8 uses at most. Each
    // entered by add(), false for a closed one; all left in the destructor.
    // The states are kept alive by their holder (the keys passed to the
    // call) for the whole use
    template<class S>
    class KeyUses {
    public:
        KeyUses() noexcept = default;
        KeyUses(const KeyUses&) = delete;
        KeyUses& operator=(const KeyUses&) = delete;

        ~KeyUses() {
            release();
        }

        // Every use left before the end of the call: the keys are no longer
        // read (openpgp's decrypt once the session key is found: a close()
        // during the rest of the message zeroes them then, DESIGN 1035)
        void release() noexcept {
            for (const auto& [p, stripe] : _held) {
                S& s = *p;
                s.gate.leave(stripe, [&s]() noexcept { s.wipe(); });
            }
            _held.clear();
        }

        void reserve(size_t n) {
            _held.reserve(n);
        }

        bool add(S& s) {
            const unsigned stripe = s.gate.enter([&s]() noexcept { s.wipe(); });
            if (stripe == KeyGate::Shut) {
                return false;
            }
            _held.emplace_back(&s, stripe);
            return true;
        }

    private:
        std::vector<std::pair<S*, unsigned>> _held;
    };

    // close() of a state S: the end marked, the zeroing done here or by the
    // last use
    template<class S>
    void close_keys(S& s) noexcept {
        s.gate.close([&s]() noexcept { s.wipe(); });
    }
}
