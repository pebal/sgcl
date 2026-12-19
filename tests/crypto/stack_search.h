//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What a call leaves on the thread's stack below its caller, searched for
// words of a secret (crypto-wipes: an HMAC key's blocks in a digest's
// message schedule, the portable AES key setup's words, the arm64 AES
// kernels' round keys), or for runs of a secret's bytes at any alignment
// (runs_left_by: what a hasher, a point or a tag leaves, DESIGN 1484;
// tests/crypto/secret_residue.cpp). The region below the caller is zeroed, the call
// made below the test's frame with the caller's callee-saved registers
// zeroed, and the same region read back word by word.
//
// The registers (DESIGN 753): every prologue below a caller saves the
// callee-saved registers it uses (x19-x28 on arm64, rbx and r12-r15 on
// x86-64) in its own frame, whatever they hold. A test body that keeps a
// word of its expected set in one across the call (under Homebrew clang
// 23.1.2 the last word it inserted: an HMAC pad's word in x26, an AES plane
// in x27) has it copied below by the prologues of the calls, and the search
// would count the test's own register as the library's residue. So the call
// runs through os::hidden_call: those registers are zeroed for the call,
// the caller's values kept inverted in hidden_call's frame (words of no
// set), and what is counted is what the call itself leaves. Not zeroed: the
// callee-saved halves of the vector registers (d8-d15 on arm64); a test
// body holding an expected 64-bit word there would be counted again (the
// runs of DESIGN 754 count none under Apple clang 21, Homebrew clang 23.1.2
// and, in a scratch harness, GCC 16). The guard against the measurement's own error coming back:
// Crypto_StackSearch.TheCallersRegistersAreNotLeftOnTheStack (mac.cpp).
//
// Only in an optimized build without a sanitizer (SGCL_TEST_STACK_WORDS):
// -O0 keeps every local in memory, and a sanitizer's frames are larger, its
// stack may be a fake one, and its checks spill registers the plain build
// keeps; the property is the release build's. On every processor: the
// roads it covers are the plain C++ ones and each machine's own.
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>

#if defined(__has_feature)
#if __has_feature(undefined_behavior_sanitizer)
#define SGCL_TEST_STACK_WORDS_UBSAN 1
#endif
#endif
#if defined(NDEBUG) && !defined(SGCL_ASAN) && !defined(SGCL_TSAN) && !defined(SGCL_TEST_STACK_WORDS_UBSAN) && (defined(__GNUC__) || defined(__clang__))
#define SGCL_TEST_STACK_WORDS 1
#endif

#if defined(SGCL_TEST_STACK_WORDS)
namespace stack_search {
    constexpr size_t searched = 16384;   // far more than the deepest call below a test

    // The stack below the caller zeroed, so that nothing the test itself
    // left there (the reference values it computed) is found. 64 bytes more
    // than found_below reads, so that every word it reads was cleared first:
    // the two frames' save areas differ by a few words (with equal arrays the
    // region read lay 8 bytes deeper than the one cleared under clang, the
    // probe of DESIGN 753)
    SGCL_NOINLINE inline void clear_below() {
        unsigned char below[searched + 64];
        sgcl::crypto::detail::secure_zero(below, sizeof below);
    }

    // How many Word-sized, Word-aligned windows of the stack below the
    // caller are one of values (all zero never counts)
    template<class Word>
    SGCL_NOINLINE size_t found_below(const std::set<Word>& values) {
        alignas(16) unsigned char below[searched];
        __asm__ __volatile__("" : : "r"(below) : "memory");   // as written by someone else: what the calls left
        size_t found = 0;
        for (size_t at = 0; at + sizeof(Word) <= sizeof below; at += sizeof(Word)) {
            Word v;
            std::memcpy(&v, below + at, sizeof v);
            if (v != Word{} && values.count(v)) {
                ++found;
            }
        }
        return found;
    }

    // The lambda, called by hidden_call (its code inlined here or not)
    template<class F>
    void run(void* f) {
        (*static_cast<const F*>(f))();
    }

    // f run below the test's frame with the callee-saved registers zeroed:
    // what it calls leaves its own words in the searched region, and no
    // prologue below finds a word of the test in a register to save. The
    // limit is above every frame, so hidden_call zeroes no stack of its own
    // (clear_below did). f must not throw: hidden_call is noexcept
    template<class F>
    SGCL_NOINLINE void call_below(const F& f) {
        sgcl::detail::os::hidden_call(&run<F>, const_cast<void*>(static_cast<const void*>(&f)), ~uintptr_t(0));
    }

    // The words left by f: the region cleared, f called below, the region read
    template<class Word, class F>
    size_t left_by(const std::set<Word>& values, const F& f) {
        clear_below();
        call_below(f);
        return found_below(values);
    }

    // A secret's runs (DESIGN 1484): every window of 8 bytes of it, at each
    // of its offsets, so that the secret is found wherever it was copied,
    // at any alignment (a password in a digest's block buffer, a digest
    // in a hasher's chaining words); a secret shorter than 8 bytes has no
    // run
    inline void add_runs(std::set<uint64_t>& runs, const void* p, size_t n) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (size_t at = 0; at + 8 <= n; ++at) {
            uint64_t v;
            std::memcpy(&v, b + at, 8);
            runs.insert(v);
        }
    }

    // How many byte offsets of the stack below the caller begin a run of
    // the set (a whole secret of n bytes left there counts n - 7); the
    // region `deep` bytes, for the calls whose frames go below `searched`
    // (a key read from PEM, an OpenPGP key's derivations)
    constexpr size_t deep = 65536;

    SGCL_NOINLINE inline void clear_deep() {
        unsigned char below[deep + 64];
        sgcl::crypto::detail::secure_zero(below, sizeof below);
    }

    SGCL_NOINLINE inline size_t runs_below(const std::set<uint64_t>& runs) {
        alignas(16) unsigned char below[deep];
        __asm__ __volatile__("" : : "r"(below) : "memory");   // as written by someone else: what the calls left
        size_t found = 0;
        for (size_t at = 0; at + 8 <= sizeof below; ++at) {
            uint64_t v;
            std::memcpy(&v, below + at, 8);
            if (v != 0 && runs.count(v)) {
                ++found;
            }
        }
        return found;
    }

    // Where they lie, for a failure's message: each run found as its depth
    // below the caller's frame (the region's top) and its offset in
    // `source`, the secret's bytes ("depth@offset", -1 where it is not one
    // of them)
    SGCL_NOINLINE inline std::string runs_where(const std::set<uint64_t>& runs, const unsigned char* source, size_t n) {
        alignas(16) unsigned char below[deep];
        __asm__ __volatile__("" : : "r"(below) : "memory");   // as runs_below reads it
        std::string out;
        for (size_t at = 0; at + 8 <= sizeof below; ++at) {
            uint64_t v;
            std::memcpy(&v, below + at, 8);
            if (v == 0 || !runs.count(v)) {
                continue;
            }
            long offset = -1;
            for (size_t k = 0; k + 8 <= n; ++k) {
                if (std::memcmp(source + k, &v, 8) == 0) {
                    offset = long(k);
                    break;
                }
            }
            out += std::to_string(sizeof below - at) + "@" + std::to_string(offset) + " ";
        }
        return out;
    }

    // The runs left by f: the region cleared, f called below, the region
    // read at every byte
    template<class F>
    size_t runs_left_by(const std::set<uint64_t>& runs, const F& f) {
        clear_deep();
        call_below(f);
        return runs_below(runs);
    }

    // runs_left_by's places, the same call made again
    template<class F>
    std::string where_left_by(const std::set<uint64_t>& runs, const void* source, size_t n, const F& f) {
        clear_deep();
        call_below(f);
        return runs_where(runs, static_cast<const unsigned char*>(source), n);
    }
}
#endif
