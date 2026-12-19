//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/core/detail/os.h>
#include <src/crypto/detail/key_gate.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace sgcl::inline v1::crypto::detail {
    constinit thread_local unsigned key_gate_stripe = 0;

    // A thread's first use of a key gate: the next stripe in turn
    unsigned key_gate_stripe_first() noexcept {
        static constinit std::atomic<unsigned> next{0};
        const unsigned s = next.fetch_add(1, std::memory_order_relaxed) % KeyGate::Stripes + 1;
        key_gate_stripe = s;
        return s;
    }

    constinit thread_local UseBlock* key_use_block = nullptr;

    namespace {
        // the thread's block let go (UseBlockRelease's destructor ran):
        // a use after it borrows a block for itself
        constinit thread_local bool key_use_released = false;

        // the blocks, newest first; a block is linked once and stays
        constinit std::atomic<UseBlock*> use_blocks{nullptr};

        // The thread's block let go when the thread ends (its words are all
        // clear then: every use ends before its call returns)
        struct UseBlockRelease {
            UseBlock* block = nullptr;

            ~UseBlockRelease() {
                key_use_released = true;
                if (block) {
                    key_use_block = nullptr;
                    block->owned.store(false, std::memory_order_release);
                }
            }
        };
    }

    UseBlock* key_use_blocks() noexcept {
        return use_blocks.load(std::memory_order_seq_cst);
    }

    UseBlock* key_use_block_first() noexcept {
        UseBlock* b = nullptr;
        for (UseBlock* p = use_blocks.load(std::memory_order_seq_cst); p && !b; p = p->next) {
            bool free = false;
            if (!p->owned.load(std::memory_order_relaxed) && p->owned.compare_exchange_strong(free, true, std::memory_order_acquire)) {
                b = p;
            }
        }
        if (!b) {
            // plain memory for the process's life, a block a thread at most
            // (threads of the past hand theirs on): never freed
            b = new (std::nothrow) UseBlock;
            if (!b) {
                sgcl::detail::os::memory_refused("a thread's block of key uses", sizeof(UseBlock));
            }
            UseBlock* head = use_blocks.load(std::memory_order_seq_cst);
            do {
                b->next = head;
            } while (!use_blocks.compare_exchange_weak(head, b, std::memory_order_seq_cst));
        }
        key_use_block = b;
        if (key_use_released) {
            // a use from a thread_local's destructor after the release ran:
            // the block lent to this use, given back as its last word clears
            b->lent = true;
            return b;
        }
        thread_local UseBlockRelease release;
        release.block = b;
        return b;
    }

    void key_use_block_lent_leave(UseBlock* b) noexcept {
        for (const auto& s : b->slot) {
            if (s.load(std::memory_order_relaxed) != 0) {   // its thread alone writes them
                return;   // an outer use still holds one
            }
        }
        b->lent = false;
        key_use_block = nullptr;
        b->owned.store(false, std::memory_order_release);
    }

    void key_use_block_full() noexcept {
        std::fputs("sgcl: crypto: a thread holds more key uses at once than its block has words (a defect of the library)\n", stderr);
        std::abort();
    }
}
