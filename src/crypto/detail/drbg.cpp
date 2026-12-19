//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/drbg.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/detail/chacha_core.h>
#include <sgcl/crypto/detail/drbg.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/drbg_aes.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <new>
#if defined(_WIN32)
#include <src/crypto/detail/win_entropy.h>
#endif
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif

namespace sgcl::inline v1::crypto::detail {
    void system_random(unsigned char* p, size_t n) noexcept {
#if SGCL_SIMULATION
        if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {
            sim::detail::draw_bytes(sim::detail::KeyCrypto, p, n);   // a run's keys are its seed's: a replay makes the same handshakes
            return;
        }
#endif
#if defined(_WIN32)
        while (n != 0) {
            const win::Ulong take = win::Ulong(std::min<size_t>(n, 1u << 30));
            if (!win::bcrypt_success(win::BCryptGenRandom(nullptr, p, take, win::BcryptUseSystemPreferredRng))) {
                no_entropy();
            }
            p += take;
            n -= take;
        }
#else
        // getentropy gives at most 256 bytes a call
        while (n != 0) {
            size_t take = std::min<size_t>(n, 256);
            if (::getentropy(p, take) != 0) {
                if (errno == EINTR) {
                    continue;
                }
                no_entropy();
            }
            p += take;
            n -= take;
        }
#endif
    }

#if defined(_WIN32)
    uint64_t drbg_system_clock() noexcept {
        return uint64_t(win::GetTickCount64()) * 1000000u;
    }
#endif

    constinit uint64_t (*drbg_clock)() noexcept = &drbg_system_clock;

    constinit void (*drbg_on_thread_exit)(const void* state, size_t size) noexcept = nullptr;

    constinit std::atomic<uint64_t> drbg_owner_word{0};

#if (defined(__linux__))
    constinit std::atomic<uint64_t>* drbg_owner_page = &drbg_owner_word;

    void drbg_map_owner() noexcept {
        const long page = ::sysconf(_SC_PAGESIZE);
        void* p = ::mmap(nullptr, size_t(page > 0 ? page : 4096), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) {
            return;
        }
        if (::madvise(p, size_t(page > 0 ? page : 4096), drbg_madv_wipeonfork) != 0) {
            ::munmap(p, size_t(page > 0 ? page : 4096));
            return;
        }
        drbg_owner_page = ::new (p) std::atomic<uint64_t>(0);
    }
#endif

    void drbg_refill_now(DrbgState& s) noexcept {
        static constexpr unsigned char nonce[12] = {};
        ChachaState c;
        chacha_load(c, s.key, nonce);
        chacha_xor(c, 0, s.buffer, s.buffer, drbg_buffer_size);
        secure_zero(&c, sizeof c);
        std::memcpy(s.key, s.buffer, drbg_key_size);
        secure_zero(s.buffer, drbg_key_size);
        s.pos = drbg_key_size;
    }

    uint64_t drbg_claim() noexcept {
        std::atomic<uint64_t>& w = drbg_owner();
        uint64_t owner = w.load(std::memory_order_relaxed);
        if (owner == 0) {
            owner = uint64_t(uint32_t(drbg_pid())) + 1;   // never 0, on Windows (pid 0) too
            w.store(owner, std::memory_order_relaxed);
        }
        return owner;
    }

    void drbg_seed(DrbgState& s) noexcept {
        secure_zero(s.buffer, sizeof s.buffer);
        system_random(s.key, drbg_key_size);
        s.owner = drbg_claim();
        s.pid = drbg_pid();
        s.given = 0;
        s.seeded_at = drbg_clock();
        ++s.reseeds;
        s.status = DrbgState::seeded;
        drbg_refill_now(s);
    }

    bool drbg_prepare(DrbgState& s) noexcept {
        if (s.status == DrbgState::dead) {
            return false;
        }
        if (s.status == DrbgState::fresh) {
#if !defined(_WIN32)
            static const bool registered = [] {
#if defined(__linux__)
                drbg_map_owner();
#endif
                return ::pthread_atfork(nullptr, nullptr, &drbg_after_fork) == 0;
            }();
            (void)registered;
#endif
            drbg_wiper.armed = true;
        }
        drbg_seed(s);
        return true;
    }

    // The reseed: fresh bytes of the system mixed into the key, the count
    // started again
    static void drbg_reseed(DrbgState& s, uint64_t now) noexcept {
        unsigned char fresh[drbg_key_size];
        system_random(fresh, drbg_key_size);
        for (size_t i = 0; i < drbg_key_size; ++i) {
            s.key[i] ^= fresh[i];
        }
        secure_zero(fresh, sizeof fresh);
        s.given = 0;
        s.seeded_at = now;
        ++s.reseeds;
    }

    void drbg_refill(DrbgState& s) noexcept {
        if (drbg_pid() != s.pid) {
            drbg_seed(s);
            return;
        }
        const uint64_t now = drbg_clock();
#if SGCL_SIMULATION
        if (s.given >= drbg_reseed_bytes || (!sim::detail::running() && now - s.seeded_at >= drbg_reseed_ns)) {   // a run's reseeds by the bytes given alone, never by the real time
#else
        if (s.given >= drbg_reseed_bytes || now - s.seeded_at >= drbg_reseed_ns) {
#endif
            drbg_reseed(s, now);
        }
        drbg_refill_now(s);
    }

    // The rest of the buffer thrown away, zeroed and not given: keystream
    // of a key a reseed has replaced, or too short for a whole key
    static void drbg_drop_rest(DrbgState& s) noexcept {
        secure_zero(s.buffer + s.pos, drbg_buffer_size - s.pos);
        s.pos = drbg_buffer_size;
    }

#if defined(SGCL_CRYPTO_ARM64)
    // n bytes of keystream from the counter block c under the round keys
    // of AES-256: aes_core.h's CTR kernel without its input, the encrypted
    // counter blocks stored as they are (no zeros written and read back to
    // be XORed), eight through the rounds together; a last part block
    // through a block on the stack, wiped. AESE and AESMC take no table and
    // the counter is public: nothing here depends on the key's value
    SGCL_TARGET_ARM64_CRYPTO
    static void drbg_aes_ctr_arm64(const AesArm64Key& k, Counter c, unsigned char* out, size_t n) noexcept {
        uint8x16_t rk[15];
        for (unsigned r = 0; r <= 14; ++r) {
            rk[r] = k.rk[r];
        }
        const auto one = [&](uint8x16_t s) SGCL_INLINE_ARM64_CRYPTO {
            for (unsigned r = 0; r < 13; ++r) {
                s = vaesmcq_u8(vaeseq_u8(s, rk[r]));
            }
            return veorq_u8(vaeseq_u8(s, rk[13]), rk[14]);
        };
        size_t blocks = n / 16;
        while (blocks >= 8) {
            uint8x16_t b[8];
            counter_blocks8<false>(c, b);
            aes_encrypt8<14>(rk, b);
            for (int i = 0; i < 8; ++i) {
                vst1q_u8(out + 16 * i, b[i]);
            }
            c = counter_add<false>(c, 8);
            out += 128;
            blocks -= 8;
        }
        for (; blocks > 0; --blocks) {
            vst1q_u8(out, one(counter_vector(c)));
            c = counter_add<false>(c, 1);
            out += 16;
        }
        if (const size_t rest = n % 16; rest != 0) {
            unsigned char last[16];
            vst1q_u8(last, one(counter_vector(c)));
            sgcl::detail::copy_bytes(out, last, rest);
            secure_zero(last, sizeof last);
        }
        // rk in registers: nothing to wipe (aes_core.h, "Round keys in registers")
    }
#endif

#if defined(SGCL_CRYPTO_X86)
    // The same on AES-NI, its blocks and counters those of aes_core.h's x86
    // CTR kernel. Written and syntax-checked on arm64 only: UNTESTED until
    // the x86-64 machine runs it (RULES 1, "Platforms")
    SGCL_TARGET_X86_AES
    static void drbg_aes_ctr_x86(const AesX86Key& k, Counter c, unsigned char* out, size_t n) noexcept {
        __m128i rk[15];
        for (unsigned r = 0; r <= 14; ++r) {
            rk[r] = k.rk[r];
        }
        size_t blocks = n / 16;
        while (blocks >= 8) {
            __m128i b[8];
            counter_blocks8_x86<false>(c, b);
            aes_encrypt8_x86<14>(rk, b);
            for (int i = 0; i < 8; ++i) {
                store128(out + 16 * i, b[i]);
            }
            c = counter_add<false>(c, 8);
            out += 128;
            blocks -= 8;
        }
        for (; blocks > 0; --blocks) {
            store128(out, aes_encrypt_x(rk, 14, counter_vector_x86(c)));
            c = counter_add<false>(c, 1);
            out += 16;
        }
        if (const size_t rest = n % 16; rest != 0) {
            unsigned char last[16];
            store128(last, aes_encrypt_x(rk, 14, counter_vector_x86(c)));
            sgcl::detail::copy_bytes(out, last, rest);
            secure_zero(last, sizeof last);
        }
        secure_zero_object(rk);   // as aes_core.h's x86 kernels, until measured on an x86 machine
    }
#endif

    constinit std::atomic<bool> drbg_large_portable{false};

    // The gate of the large path's AES: asked a request, after its length
    // check (cpu.h: a static const of one query, or a constant where the
    // target promises the instructions, as macOS's on Apple silicon does)
    static bool drbg_aes_gate() noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        return sgcl::detail::cpu::crypto();
#elif defined(SGCL_CRYPTO_X86)
        return sgcl::detail::cpu::aes();
#else
        return false;
#endif
    }

    bool drbg_large_on_aes() noexcept {
        return !drbg_large_portable.load(std::memory_order_relaxed) && drbg_aes_gate();
    }

    bool drbg_aes_keystream([[maybe_unused]] const unsigned char* key, [[maybe_unused]] uint64_t hi, [[maybe_unused]] uint64_t lo,
                            [[maybe_unused]] unsigned char* out, [[maybe_unused]] size_t n) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (sgcl::detail::cpu::crypto()) {
            AesArm64Key k;
            aes_setup_arm64(k, key, drbg_key_size);
            drbg_aes_ctr_arm64(k, Counter{hi, lo}, out, n);
            secure_zero(&k, sizeof k);
            return true;
        }
#elif defined(SGCL_CRYPTO_X86)
        if (sgcl::detail::cpu::aes()) {
            AesX86Key k;
            aes_setup_x86(k, key, drbg_key_size);
            drbg_aes_ctr_x86(k, Counter{hi, lo}, out, n);
            secure_zero(&k, sizeof k);
            return true;
        }
#endif
        return false;
    }

    void drbg_large_fill(DrbgState& s, unsigned char* out, size_t n) noexcept {
        static constexpr unsigned char nonce[12] = {};
        // the child of a fork that ran no atfork handlers where no page
        // wiped the owner word (macOS, an old Linux kernel): its one-time
        // key would come from the buffer it shares with its parent, and the
        // two would give the same output, all of it. One getpid a request
        // over 1 KiB
        if (drbg_pid() != s.pid) {
            drbg_seed(s);
        }
        // the cipher, once a request (drbg_aes.h): a piece of at most
        // 64 KiB under AES, of at most 256 GiB under ChaCha20
        const bool aes = drbg_large_on_aes();
        const uint64_t piece = aes ? drbg_aes_piece : drbg_chacha_piece;
        while (n != 0) {
            // A key comes whole from a buffer made under the key in effect.
            // The limit passed: reseeded, the rest of the buffer (made under
            // the key before the reseed) dropped and the buffer refilled
            // under the reseeded key, which the key then comes from: a large
            // request counts its bytes at once and takes its key from the
            // buffer, which a refill fills only every 17 such keys, so with
            // the refill's check alone a thread whose requests are large gave
            // past the limit by up to 16 of them, and a reseed of the key
            // alone reached the output only at the next refill (DESIGN 945).
            // Fewer than 32 bytes left: dropped, and refilled through the
            // checks, so that no key straddles a refill that reseeds. The
            // minute stays the refill's, which reads the clock
            if (s.given >= drbg_reseed_bytes) [[unlikely]] {
                drbg_reseed(s, drbg_clock());
                drbg_drop_rest(s);
                drbg_refill_now(s);
            } else if (drbg_buffer_size - s.pos < drbg_key_size) [[unlikely]] {
                drbg_drop_rest(s);
                drbg_refill(s);
            }
            const size_t m = size_t(std::min<uint64_t>(n, piece));
            unsigned char k[drbg_key_size];
            drbg_take(s, k, drbg_key_size);   // within the buffer: no refill
            if (aes) {
                (void)drbg_aes_keystream(k, 0, 0, out, m);   // the gate said yes: it runs
                secure_zero(k, sizeof k);
            } else {
                ChachaState c;
                chacha_load(c, k, nonce);
                secure_zero(k, sizeof k);
                sgcl::detail::fill_bytes(out, 0, m);
                chacha_xor(c, 0, out, out, m);
                secure_zero(&c, sizeof c);
            }
            s.given += m;
            out += m;
            n -= m;
            // this piece took the count past the limit: the rest of the
            // buffer dropped, so that nothing more is given under this seed;
            // the next byte comes after a reseed (the refill's, or the one
            // above)
            if (s.given >= drbg_reseed_bytes) [[unlikely]] {
                drbg_drop_rest(s);
            }
        }
    }
}

#if SGCL_SIMULATION
namespace sgcl::inline v1::crypto::detail {
    // A run's start and end (src/sim/world.cpp): every thread's generator
    // seeded again at its next call, from the run's draws inside it and from
    // the system after it
    void drbg_sim_bump() noexcept {
        drbg_owner().fetch_add(uint64_t(1) << 40, std::memory_order_relaxed);
    }
}
#endif

namespace sgcl::inline v1::crypto::detail {
    void no_entropy() noexcept {
        std::fputs("sgcl::crypto::random: the operating system gave no random bytes\n", stderr);
        std::terminate();
    }
}
