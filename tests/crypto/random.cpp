//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// random, constant_time::equal, secure_zero and the module's error: random
// bytes of every size, never the same twice (across threads too), roughly
// even over the byte values; the generator's erasure, its reseeds after a
// mebibyte and after a minute, its state zeroed at a thread's end, a
// forked child's stream of its own; a request over 1 KiB as the keystream
// of its pieces, on the AES path and on the ChaCha20 one (DESIGN 957);
// equal on every length and every single difference; the zeros a buffer is
// left with; the error's words.
#include <tests/common/text_bytes.h>
#include <tests/crypto/digest_common.h>
#include <tests/common/eventually.h>
#include <tests/crypto/stack_search.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <src/crypto/detail/drbg_aes.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <functional>
#include <set>
#include <thread>
#include <vector>

#if SGCL_TEST_OPENSSL
#include <openssl/evp.h>
#endif

#if defined(_WIN32)
#include <type_traits>
#include <windows.h>
#include <bcrypt.h>
#include <src/crypto/detail/win_entropy.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include <csignal>
#include <sys/syscall.h>
#endif

using namespace crypto_test;

TEST(Crypto_Random, FillsWholeBuffersPastOneCall) {
    for (size_t n : {0u, 1u, 255u, 256u, 257u, 1000u, 4096u, 100000u}) {
        auto b = crypto::random::bytes(n);
        ASSERT_EQ(b.size(), n);
        if (n >= 257) {
            // the last call's piece is filled too: 32 zero bytes at the end
            // of a random buffer have a chance of 2^-256
            bool tail_zero = true;
            for (size_t i = n - 32; i < n; ++i) {
                tail_zero &= b[i] == byte(0);
            }
            EXPECT_FALSE(tail_zero) << n;
        }
    }
    bytes_t buf(1000, 0);
    crypto::random::fill(out_view(buf));
    size_t zeros = 0;
    for (auto x : buf) {
        zeros += x == 0;
    }
    EXPECT_LT(zeros, 30u);   // about 4 expected
}

TEST(Crypto_Random, NeverTheSameAndEvenlySpread) {
    std::set<std::string> seen;
    for (int i = 0; i < 1000; ++i) {
        auto b = crypto::random::bytes(16);
        EXPECT_TRUE(seen.insert(hex(b)).second);
    }
    // 256 000 bytes: each value about 1000 times; 800…1200 is past six
    // standard deviations (sqrt(1000) ≈ 31.6)
    std::array<size_t, 256> count {};
    auto b = crypto::random::bytes(256000);
    for (auto x : b) {
        ++count[size_t(x)];
    }
    for (size_t v = 0; v < 256; ++v) {
        EXPECT_GT(count[v], 800u) << v;
        EXPECT_LT(count[v], 1200u) << v;
    }
}

// The generator of detail/drbg.h: the thread's state, its reseeds, its
// end, a fork
namespace {
    using sgcl::crypto::detail::DrbgState;
    namespace drbg = sgcl::crypto::detail;

    DrbgState& state() {
        return drbg::drbg_state;
    }

    std::string take_hex(size_t n) {
        bytes_t b(n);
        crypto::random::fill(out_view(b));
        return hex(b);
    }

    // The bytes of the thread's buffer not given yet: the keys a request
    // over 1 KiB could take from it, and the bytes a smaller one would get
    bytes_t buffer_left() {
        const DrbgState& s = state();
        return bytes_t(s.buffer + s.pos, s.buffer + drbg::drbg_buffer_size);
    }

    // The cipher of a request over 1 KiB (src/crypto/detail/drbg_aes.h):
    // AES-256-CTR, or ChaCha20, the portable path
    enum class LargePath { aes, chacha };

    // The tests of requests over 1 KiB run on both paths in one program:
    // ChaCha20 by the test hook whatever the processor has, AES where the
    // processor and the library have it (not in tests_crypto_portable,
    // whose library is SGCL_CRYPTO_PORTABLE's: there it skips)
    class Crypto_RandomLarge : public testing::TestWithParam<LargePath> {
    protected:
        void SetUp() override {
            drbg::drbg_large_portable = GetParam() == LargePath::chacha;
            if (aes() && !drbg::drbg_large_on_aes()) {
                GTEST_SKIP() << "no AES path here: the processor has no AES instructions, or the library is the portable one";
            }
            ASSERT_EQ(drbg::drbg_large_on_aes(), aes());
        }

        void TearDown() override {
            drbg::drbg_large_portable = false;
        }

        bool aes() const {
            return GetParam() == LargePath::aes;
        }

        // the bytes of a piece, each under a key of its own
        size_t piece() const {
            return size_t(aes() ? drbg::drbg_aes_piece : drbg::drbg_chacha_piece);
        }

        // the keys a request of n bytes takes from the buffer: one a piece
        size_t keys(size_t n) const {
            return (n + piece() - 1) / piece();
        }
    };

    INSTANTIATE_TEST_SUITE_P(Path, Crypto_RandomLarge, testing::Values(LargePath::aes, LargePath::chacha),
                             [](const testing::TestParamInfo<LargePath>& p) { return std::string(p.param == LargePath::aes ? "Aes" : "Chacha"); });

#if SGCL_TEST_OPENSSL
    constexpr size_t Block = 64;   // the bytes of a request compared: its first 64

    // The oracle of a piece of a request over 1 KiB: its bytes are the
    // keystream under its one-time key, the counter from 0, over zeros, by
    // OpenSSL: AES-256-CTR (EVP_aes_256_ctr, its 16-byte IV the first
    // counter block, all zeros, the whole block a big-endian number) or
    // ChaCha20 (RFC 8439, EVP_chacha20, its 16-byte IV the block counter
    // and the nonce, all zeros)
    bytes_t keystream(LargePath path, const unsigned char* key, size_t n, const unsigned char* iv = nullptr) {
        const unsigned char zero_iv[16] = {};
        const bytes_t zeros(n);
        bytes_t out(n);
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        int len = 0;
        const EVP_CIPHER* cipher = path == LargePath::aes ? EVP_aes_256_ctr() : EVP_chacha20();
        const bool ok = ctx != nullptr && EVP_EncryptInit_ex(ctx, cipher, nullptr, key, iv != nullptr ? iv : zero_iv) == 1 &&
                        EVP_EncryptUpdate(ctx, out.data(), &len, zeros.data(), int(n)) == 1 && size_t(len) == n;
        EVP_CIPHER_CTX_free(ctx);
        EXPECT_TRUE(ok) << "OpenSSL's keystream failed";
        return out;
    }

    // The first bytes under every 32 bytes of a buffer a test copied
    // (buffer_left): every key a request could have taken from there
    struct KeysOfABuffer {
        std::vector<bytes_t> blocks;   // the first Block bytes under the key at each offset

        KeysOfABuffer(LargePath path, const bytes_t& copy) {
            for (size_t at = 0; at + drbg::drbg_key_size <= copy.size(); ++at) {
                blocks.push_back(keystream(path, copy.data() + at, Block));
            }
        }

        // the offsets whose key gives a request's first bytes
        std::vector<size_t> offsets(const bytes_t& out) const {
            std::vector<size_t> found;
            for (size_t at = 0; at < blocks.size(); ++at) {
                if (out.size() >= Block && std::memcmp(blocks[at].data(), out.data(), Block) == 0) {
                    found.push_back(at);
                }
            }
            return found;
        }
    };

    // The first offset where two byte strings differ, or their common length
    size_t first_difference(const bytes_t& a, const bytes_t& b) {
        const size_t n = std::min(a.size(), b.size());
        return size_t(std::mismatch(a.begin(), a.begin() + std::ptrdiff_t(n), b.begin()).first - a.begin());
    }
#endif
}

TEST(Crypto_Random, ThreadsNeverRepeatAndSmallRequestsSpreadEvenly) {
    // eight threads, 500 requests of 32 bytes each: no two alike
    std::vector<std::vector<std::string>> got(8);
    std::vector<std::thread> threads;
    for (size_t t = 0; t < got.size(); ++t) {
        threads.emplace_back([&got, t] {
            for (int i = 0; i < 500; ++i) {
                got[t].push_back(take_hex(32));
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    std::set<std::string> seen;
    for (auto& g : got) {
        for (auto& x : g) {
            EXPECT_TRUE(seen.insert(x).second);
        }
    }
    // 256 000 bytes in requests of 32, through the buffer: each value
    // about 1000 times, as for the large request above
    std::array<size_t, 256> count {};
    bytes_t b(32);
    for (int i = 0; i < 8000; ++i) {
        crypto::random::fill(out_view(b));
        for (auto x : b) {
            ++count[x];
        }
    }
    for (size_t v = 0; v < 256; ++v) {
        EXPECT_GT(count[v], 800u) << v;
        EXPECT_LT(count[v], 1200u) << v;
    }
}

// On a thread of its own, far from the limit: a request over 1 KiB past
// it refills the buffer before its key (DESIGN 945), which the program's
// main thread may have reached in the tests before this one
TEST(Crypto_Random, TheBytesGivenAreErased) {
    std::thread t([] {
        (void)take_hex(1);
        DrbgState& s = state();
        ASSERT_EQ(s.status, DrbgState::seeded);
        for (size_t n : {1u, 31u, 32u, 100u, 543u, 1000u}) {
            (void)take_hex(n);
            for (size_t i = 0; i < s.pos; ++i) {
                ASSERT_EQ(s.buffer[i], 0) << n << " at " << i;
            }
        }
        // a large request takes its one-time key from the buffer: 32 bytes
        if (s.pos > drbg::drbg_buffer_size - 32) {
            (void)take_hex(drbg::drbg_buffer_size - s.pos);
            (void)take_hex(1);
        }
        const uint32_t before = s.pos;
        (void)take_hex(5000);
        EXPECT_EQ(s.pos, before + 32);
    });
    t.join();
}

// The reseed by the bytes given, measured on a thread of its own: its
// state is seeded at the thread's first call, given 1 after it, whatever
// the program's other tests drew on theirs. On the program's main thread
// the count stood where the tests before it in a random order left it, and
// a request over 1 KiB counted its bytes without asking for the reseed
// (until DESIGN 945): the stage close's run found it past the limit, the
// loop's first refill reseeded at once, given + made 1 164 209
namespace {
    struct Measured {
        uint64_t first_seeds = 0;   // the thread's seeds when it starts counting
        uint64_t given = 0;         // its state's count then
        uint64_t made = 0;          // the bytes of its fills of 512
        uint64_t after = 0;         // its seeds when it stops
    };

    // Fills of 512 bytes until the thread's state reseeds
    Measured fills_to_a_reseed() {
        Measured m;
        (void)take_hex(1);
        DrbgState& s = state();
        m.first_seeds = s.reseeds;
        m.given = s.given;
        bytes_t b(512);
        while (s.reseeds == m.first_seeds && m.made < 4 * drbg::drbg_reseed_bytes) {
            crypto::random::fill(out_view(b));
            m.made += b.size();
        }
        m.after = s.reseeds;
        return m;
    }

    void expect_a_reseed_after_a_mebibyte(const Measured& m) {
        EXPECT_EQ(m.first_seeds, 1u);   // the thread's first seed
        EXPECT_EQ(m.given, 1u);
        EXPECT_EQ(m.after, 2u);
        // at the first refill past the limit: within a buffer and a request
        EXPECT_GE(m.given + m.made, drbg::drbg_reseed_bytes);
        EXPECT_LE(m.given + m.made, drbg::drbg_reseed_bytes + drbg::drbg_buffer_size + 512);
    }
}

TEST(Crypto_Random, ReseedAfterAMebibyte) {
    Measured m;
    std::thread t([&m] { m = fills_to_a_reseed(); });
    t.join();
    expect_a_reseed_after_a_mebibyte(m);
}

// The same beside another thread of the process drawing requests of 100
// and of 5000 bytes all the while: each thread's state is its own
// (thread_local), so no byte of the other's reaches a count of the
// measured one, however the two interleave; the other's own count stays
// below the limit and one large request with its key: the request that
// passes the limit drops the rest of its buffer, so the next request of
// 100 comes after a reseed (until fix round 1 of DESIGN 945 from that
// rest, under the old seed)
TEST(Crypto_Random, ReseedAfterAMebibyteBesideAnotherConsumer) {
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> rounds{0};
    std::atomic<uint64_t> worst{0};
    std::thread consumer([&] {
        bytes_t small(100), large(5000);
        while (!stop.load()) {
            crypto::random::fill(out_view(small));
            crypto::random::fill(out_view(large));
            worst.store(std::max(worst.load(), state().given));
            rounds.fetch_add(1);
        }
    });
    const bool started = test_wait::eventually([&] { return rounds.load() > 0; });
    Measured m;
    std::thread t([&m] { m = fills_to_a_reseed(); });
    t.join();
    stop = true;
    consumer.join();
    EXPECT_TRUE(started) << "the other consumer drew nothing within the hang net";
    expect_a_reseed_after_a_mebibyte(m);
    EXPECT_LT(worst.load(), drbg::drbg_reseed_bytes + drbg::drbg_key_size + 5000);
}

// A request over 1 KiB once the limit is passed: reseeded before it takes
// its key. Until DESIGN 945 only a refill asked, and a large request takes
// 32 bytes of the buffer for its key, so the reseed came up to 16 large
// requests later, each counted in full. The request of 1 MiB takes a key a
// piece: 16 under AES, one under ChaCha20
TEST_P(Crypto_RandomLarge, ALargeRequestPastTheLimitReseedsBeforeItsKey) {
    uint64_t r0 = 0, r1 = 0, r2 = 0, g1 = 0, g2 = 0;
    const size_t big_keys = keys(drbg::drbg_reseed_bytes);
    std::thread t([&] {
        (void)take_hex(1);   // seeded: given 1, 543 bytes left in the buffer
        DrbgState& s = state();
        r0 = s.reseeds;
        bytes_t big(drbg::drbg_reseed_bytes);
        crypto::random::fill(out_view(big));   // its key from the buffer, no refill: given past the limit
        r1 = s.reseeds;
        g1 = s.given;
        bytes_t next(drbg::drbg_large + 1);
        crypto::random::fill(out_view(next));
        r2 = s.reseeds;
        g2 = s.given;
    });
    t.join();
    EXPECT_EQ(r1, r0);   // a request runs under the seed it started with
    EXPECT_EQ(g1, 1 + big_keys * drbg::drbg_key_size + drbg::drbg_reseed_bytes);
    EXPECT_EQ(r2, r0 + 1);   // reseeded before the next request's key
    EXPECT_EQ(g2, drbg::drbg_key_size + drbg::drbg_large + 1);   // counted from the reseed: its key and its bytes
}

// And that request's key comes from a buffer made under the reseeded key.
// Until fix round 1 of DESIGN 945 the reseed mixed the fresh bytes into
// the thread's key alone, and the request took its key from the buffer
// made before it: up to 16 large requests after the reseed were ChaCha20
// under keys of the old buffer, the fresh bytes reaching the output only
// at the next refill (the review's probe: 15 of 15 requests). The oracle,
// OpenSSL's cipher of the path under every 32 bytes of the buffer copied
// before the request of 1 MiB: that request is one of them (the control,
// its first piece's key the first 32 bytes), the next request none
TEST_P(Crypto_RandomLarge, ALargeRequestPastTheLimitTakesAFreshKey) {
#if SGCL_TEST_OPENSSL
    bytes_t before, big(drbg::drbg_reseed_bytes), next(drbg::drbg_large + 1);
    std::thread t([&] {
        (void)take_hex(1);
        before = buffer_left();
        crypto::random::fill(out_view(big));
        crypto::random::fill(out_view(next));
    });
    t.join();
    const KeysOfABuffer keys(GetParam(), before);
    EXPECT_EQ(keys.offsets(big), std::vector<size_t>{0});
    EXPECT_EQ(keys.offsets(next), std::vector<size_t>{});
#else
    GTEST_SKIP() << "no OpenSSL in this build: the test's oracle of the ciphers";
#endif
}

// Nor is a byte of that buffer given after the request that passed the
// limit: a request of 1 KiB or less comes from a buffer refilled after a
// reseed. Until fix round 1 of DESIGN 945 it came from the bytes the
// buffer still held, made under the seed whose limit was passed
TEST_P(Crypto_RandomLarge, NoByteOfTheBufferFollowsARequestPastTheLimit) {
    bytes_t before, big(drbg::drbg_reseed_bytes), small(64);
    uint64_t r0 = 0, r1 = 0;
    std::thread t([&] {
        (void)take_hex(1);
        before = buffer_left();
        r0 = state().reseeds;
        crypto::random::fill(out_view(big));
        crypto::random::fill(out_view(small));
        r1 = state().reseeds;
    });
    t.join();
    EXPECT_EQ(r1, r0 + 1);
    EXPECT_TRUE(std::search(before.begin(), before.end(), small.begin(), small.end()) == before.end());
}

// A large request's key comes whole from one buffer. One byte, then
// sixteen keys of 32, leave 31 bytes in the buffer (pos 545): the
// seventeenth key took them and the first byte of the next buffer, made
// after the refill's checks, so a reader of the state before the refill
// guessed 8 bits of a key the refill's reseed should have made new (review
// O1 of DESIGN 945, on the base too). Now the 31 are dropped and the key
// comes from the new buffer: no key of the 31 bytes and one more is the
// request's (the oracle: OpenSSL's cipher of the path under each of the 256)
TEST_P(Crypto_RandomLarge, ALargeRequestsKeyComesFromOneBuffer) {
#if SGCL_TEST_OPENSSL
    bytes_t first_buffer, first(drbg::drbg_large + 1), last(drbg::drbg_large + 1), rest;
    uint32_t pos = 0;
    std::thread t([&] {
        (void)take_hex(1);
        first_buffer = buffer_left();
        crypto::random::fill(out_view(first));
        for (int i = 1; i < 16; ++i) {
            (void)take_hex(drbg::drbg_large + 1);
        }
        pos = state().pos;
        rest = buffer_left();
        crypto::random::fill(out_view(last));
    });
    t.join();
    ASSERT_EQ(pos, drbg::drbg_key_size + 1 + 16 * drbg::drbg_key_size);   // the thread key's 32, the byte, the keys
    ASSERT_EQ(rest.size(), drbg::drbg_key_size - 1);
    EXPECT_EQ(KeysOfABuffer(GetParam(), first_buffer).offsets(first), std::vector<size_t>{0});   // the control
    size_t straddled = 0;
    unsigned char key[drbg::drbg_key_size];
    std::memcpy(key, rest.data(), rest.size());
    for (unsigned b = 0; b < 256; ++b) {
        key[drbg::drbg_key_size - 1] = static_cast<unsigned char>(b);
        straddled += std::memcmp(keystream(GetParam(), key, Block).data(), last.data(), Block) == 0;
    }
    EXPECT_EQ(straddled, 0u);
#else
    GTEST_SKIP() << "no OpenSSL in this build: the test's oracle of the ciphers";
#endif
}

// Forty requests of 128 KiB (5 MiB): the count stays below the limit and
// one piece with its key, and the state reseeds at the start of every
// ninth (eight give 1 + 8 x (32 + 131 072) = 1 048 833 under ChaCha20, one
// piece a request, and 1 + 8 x (2 x 32 + 131 072) = 1 049 089 under AES,
// two pieces of 64 KiB: past the limit). Before DESIGN 945 only the refill
// every 17 keys asked: the count reached 2 097 665 under the first seed
// and 2 228 737 (17 requests) under the second, two reseeds in the forty.
// And no request after one that passed the limit is the path's cipher
// under a key of the buffer as it stood before that request (the oracle:
// OpenSSL under every 32 bytes of it, the next 17 requests). After the
// first round of DESIGN 945 18 were, their reseeds in the count alone: the
// 8 after the 8th request, 9 after the 24th, 1 after the 32nd; on the base
// 81 pairs (ChaCha20, the only path then)
TEST_P(Crypto_RandomLarge, LargeRequestsStayWithinTheLimitAndOneRequest) {
    constexpr size_t n = 128 * 1024;
    constexpr size_t requests = 40;
    uint64_t worst = 0, reseeds = 0;
    std::vector<bytes_t> before(requests), out(requests);
    std::vector<uint64_t> given(requests);
    std::thread t([&] {
        (void)take_hex(1);
        DrbgState& s = state();
        const uint64_t r0 = s.reseeds;
        bytes_t b(n);
        for (size_t i = 0; i < requests; ++i) {
            before[i] = buffer_left();
            crypto::random::fill(out_view(b));
            out[i].assign(b.begin(), b.begin() + 64);
            given[i] = s.given;
            worst = std::max(worst, s.given);
        }
        reseeds = s.reseeds - r0;
    });
    t.join();
    EXPECT_EQ(worst, 1 + 8 * (keys(n) * drbg::drbg_key_size + n));
    EXPECT_LT(worst, drbg::drbg_reseed_bytes + drbg::drbg_key_size + std::min(n, piece()));
    EXPECT_EQ(reseeds, 4u);   // at the 9th, 17th, 25th and 33rd request
#if SGCL_TEST_OPENSSL
    EXPECT_EQ(KeysOfABuffer(GetParam(), before[0]).offsets(out[0]), std::vector<size_t>{0});   // the control
    size_t passed = 0;
    for (size_t i = 0; i < requests; ++i) {
        if (given[i] < drbg::drbg_reseed_bytes) {
            continue;
        }
        ++passed;
        const KeysOfABuffer before_i(GetParam(), before[i]);
        for (size_t j = i + 1; j < std::min(requests, i + 18); ++j) {
            EXPECT_EQ(before_i.offsets(out[j]), std::vector<size_t>{}) << "request " << j + 1 << " under a key of the buffer before request " << i + 1;
        }
    }
    EXPECT_EQ(passed, 5u);   // the 8th, 16th, 24th, 32nd and 40th request passed the limit
#endif
}

// A request over 1 KiB is the keystream of its pieces (DESIGN 957), each
// under a one-time key of its own, the buffer's next 32 bytes in turn:
// under AES pieces of 64 KiB, a second piece the stream of its own key and
// not the first key's stream continued; under ChaCha20 one piece, the
// whole request one key's stream. The lengths around the blocks and the
// piece: 1025 (64 blocks and a byte), 1039 (and 15 bytes, the longest part
// block), 4096, 65 536 (one whole piece), 65 537 (a second piece of one
// byte), 200 000 (three pieces and 3 392 bytes, whole blocks). The output
// lies in front of 16 bytes the request must not touch
TEST_P(Crypto_RandomLarge, ARequestIsTheKeystreamOfItsPieces) {
#if SGCL_TEST_OPENSSL
    size_t continued = 0;   // pieces compared with the first key's stream continued
    for (size_t n : {size_t(1025), size_t(1039), size_t(4096), size_t(65536), size_t(65537), size_t(200000)}) {
        SCOPED_TRACE(n);
        bytes_t before, out(n + 16, 0xa5);
        uint32_t pos_before = 0, pos_after = 0;
        std::thread t([&] {
            (void)take_hex(1);
            pos_before = state().pos;
            before = buffer_left();
            crypto::random::fill(sgcl::span<byte>(reinterpret_cast<byte*>(out.data()), n));
            pos_after = state().pos;
        });
        t.join();
        const size_t pieces = keys(n);
        ASSERT_LE(pieces * drbg::drbg_key_size, before.size());
        ASSERT_EQ(pos_after, pos_before + pieces * drbg::drbg_key_size);   // the keys from that buffer, no refill
        EXPECT_EQ(bytes_t(out.begin() + std::ptrdiff_t(n), out.end()), bytes_t(16, 0xa5));   // nothing past the request
        out.resize(n);
        bytes_t expected;
        for (size_t j = 0; j < pieces; ++j) {
            const bytes_t k = keystream(GetParam(), before.data() + j * drbg::drbg_key_size, std::min(piece(), n - j * piece()));
            expected.insert(expected.end(), k.begin(), k.end());
        }
        EXPECT_EQ(first_difference(out, expected), n);
        if (pieces > 1) {
            const bytes_t one_key = keystream(GetParam(), before.data(), n);
            EXPECT_LT(first_difference(out, one_key), n);
            for (size_t j = 1; j < pieces; ++j) {
                const size_t at = j * piece();
                if (n - at >= 16) {   // a block: equal by chance with 2^-128
                    EXPECT_NE(std::memcmp(out.data() + at, one_key.data() + at, 16), 0) << "piece " << j;
                    ++continued;
                }
            }
        }
    }
    EXPECT_EQ(continued, aes() ? 3u : 0u);   // 200 000's second, third and fourth pieces (65 537's second is one byte)
#else
    GTEST_SKIP() << "no OpenSSL in this build: the test's oracle of the ciphers";
#endif
}

// The edge of the two paths: a request of 1024 bytes comes from the
// buffer (the 543 bytes left after one, then a refill's 481), one of 1025
// from a one-time key, the buffer's next 32 bytes and no other of them
TEST_P(Crypto_RandomLarge, ARequestOf1024IsTheBuffersAndOf1025AKeys) {
    bytes_t before_small, small(drbg::drbg_large), before_large, large(drbg::drbg_large + 1);
    uint32_t pos_small = 0, pos_large = 0, pos_after = 0;
    std::thread t([&] {
        (void)take_hex(1);
        before_small = buffer_left();
        crypto::random::fill(out_view(small));
        pos_small = state().pos;
        before_large = buffer_left();
        pos_large = state().pos;
        crypto::random::fill(out_view(large));
        pos_after = state().pos;
    });
    t.join();
    ASSERT_EQ(before_small.size(), drbg::drbg_buffer_size - drbg::drbg_key_size - 1);
    EXPECT_TRUE(std::equal(before_small.begin(), before_small.end(), small.begin()));
    EXPECT_EQ(pos_small, drbg::drbg_key_size + (drbg::drbg_large - before_small.size()));   // a refill: its key, then 481 given
    EXPECT_EQ(pos_after, pos_large + drbg::drbg_key_size);
#if SGCL_TEST_OPENSSL
    EXPECT_EQ(hex(large), hex(keystream(GetParam(), before_large.data(), large.size())));
#endif
}

// Two threads at once, each with a generator of its own: each request is
// the keystream of keys from its own thread's buffer, and the two differ
TEST_P(Crypto_RandomLarge, TwoThreadsTakeTheirKeysFromTheirOwnBuffers) {
    struct Drawn {
        bytes_t before, out = bytes_t(65537);
        bool met = false;
    };
    Drawn a, b;
    std::atomic<int> ready{0};
    const auto draw = [&ready](Drawn& d) {
        (void)take_hex(1);
        d.before = buffer_left();
        ready.fetch_add(1);
        d.met = test_wait::eventually([&] { return ready.load() == 2; });   // both seeded before either draws
        crypto::random::fill(out_view(d.out));
    };
    std::thread ta(draw, std::ref(a)), tb(draw, std::ref(b));
    ta.join();
    tb.join();
    EXPECT_TRUE(a.met && b.met) << "the other thread did not come within the hang net";
    EXPECT_NE(hex(a.before), hex(b.before));
    EXPECT_NE(hex(a.out), hex(b.out));
#if SGCL_TEST_OPENSSL
    for (const Drawn* d : {&a, &b}) {
        bytes_t expected;
        for (size_t j = 0; j < keys(d->out.size()); ++j) {
            const bytes_t k = keystream(GetParam(), d->before.data() + j * drbg::drbg_key_size, std::min(piece(), d->out.size() - j * piece()));
            expected.insert(expected.end(), k.begin(), k.end());
        }
        EXPECT_EQ(first_difference(d->out, expected), d->out.size());
    }
#endif
}

// The large path's AES entry, through which its pieces run
// (drbg_aes_keystream), on FIPS 197 Appendix C.3 (the vector as
// tests/crypto/cipher_vectors.cpp has it; the text is not on this
// machine): AES-256 under 00 01 .. 1f of the block 00 11 .. ff is
// 8e a2 .. 89, so the keystream from that counter block starts with it; a
// part block alone gives its first 13 bytes and writes nothing past them.
// Against OpenSSL's AES-256-CTR from the same counter block: 16 x 9 + 5
// bytes (eight blocks together, one alone, a part block), and from a
// counter whose low half carries into the high one within a group of eight
TEST(Crypto_Random, TheLargePathsAesOnFips197AppendixC3) {
    unsigned char key[32];
    for (unsigned i = 0; i < 32; ++i) {
        key[i] = static_cast<unsigned char>(i);
    }
    unsigned char out[16];
    if (!drbg::drbg_aes_keystream(key, 0x0011223344556677u, 0x8899aabbccddeeffu, out, sizeof out)) {
        GTEST_SKIP() << "no AES path here: the processor has no AES instructions, or the library is the portable one";
    }
    EXPECT_EQ(hex(out, 16), "8ea2b7ca516745bfeafc49904b496089");
    unsigned char part[16];
    std::memset(part, 0xa5, sizeof part);
    ASSERT_TRUE(drbg::drbg_aes_keystream(key, 0x0011223344556677u, 0x8899aabbccddeeffu, part, 13));
    EXPECT_EQ(hex(part, 13), "8ea2b7ca516745bfeafc49904b");
    EXPECT_EQ(hex(part + 13, 3), "a5a5a5");
#if SGCL_TEST_OPENSSL
    const unsigned char iv[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    bytes_t mine(16 * 9 + 5);
    ASSERT_TRUE(drbg::drbg_aes_keystream(key, 0x0011223344556677u, 0x8899aabbccddeeffu, mine.data(), mine.size()));
    EXPECT_EQ(hex(mine), hex(keystream(LargePath::aes, key, mine.size(), iv)));
    const unsigned char carry_iv[16] = {0, 0, 0, 0, 0, 0, 0, 7, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xfd};
    bytes_t carried(16 * 12);
    ASSERT_TRUE(drbg::drbg_aes_keystream(key, 7, ~uint64_t(0) - 2, carried.data(), carried.size()));
    EXPECT_EQ(hex(carried), hex(keystream(LargePath::aes, key, carried.size(), carry_iv)));
#endif
}

#if defined(SGCL_TEST_STACK_WORDS) && defined(SGCL_CRYPTO_NEON) && defined(SGCL_CRYPTO_ARM64) && SGCL_TEST_OPENSSL
// What a request over 1 KiB leaves on its thread's stack below the caller
// (the random page's "Fast key erasure"), searched through stack_search.h
// (an optimized build without a sanitizer, arm64's paths): under AES no
// 16 bytes of its keys nor of their round keys, after a request of 1025,
// 4096 and 65 537 bytes (two pieces, a part block). Under ChaCha20, the
// portable path, the one-time key's two halves are found there, as on the
// base before DESIGN 957 (the probe of the package: 2, 2 and 2 at these
// lengths, 4 at 1100): they give that request's bytes and no other, and
// are printed, not asserted. Printed beside them, for the page: how many
// 16-byte blocks of a request's own output stay there, searched after a
// second request of the same length whose output the oracle predicts from
// the buffer copied before both
TEST_P(Crypto_RandomLarge, ARequestOnAesLeavesNoKeyOnTheStack) {
    using Lanes = std::array<uint32_t, 4>;
    const auto lanes = [](const unsigned char* p) {
        Lanes v;
        std::memcpy(v.data(), p, 16);
        return v;
    };
    for (size_t n : {size_t(1025), size_t(4096), size_t(65537)}) {
        SCOPED_TRACE(n);
        size_t values = 0, key_words = 0, out_words = 0;
        bool predicted = false;
        std::thread t([&] {
            (void)take_hex(1);
            const bytes_t before = buffer_left();
            std::set<Lanes> secret, given;
            bytes_t expected;
            for (size_t j = 0; j < keys(n); ++j) {
                const unsigned char* key = before.data() + j * drbg::drbg_key_size;
                secret.insert(lanes(key));
                secret.insert(lanes(key + 16));
                if (aes()) {
                    drbg::AesEncryptKey k;
                    drbg::aes_setup(k, key, drbg::drbg_key_size);
                    for (unsigned r = 0; r <= k.rounds; ++r) {
                        secret.insert(lanes(reinterpret_cast<const unsigned char*>(&k.arm64.rk[r])));
                    }
                    drbg::aes_key_wipe(k);
                }
                // the second request's piece j: its key the one after the first request's
                const bytes_t piece_j = keystream(GetParam(), key + keys(n) * drbg::drbg_key_size, std::min(piece(), n - j * piece()));
                expected.insert(expected.end(), piece_j.begin(), piece_j.end());
            }
            for (size_t at = 0; at + 16 <= n; at += 16) {
                given.insert(lanes(expected.data() + at));
            }
            values = secret.size();
            bytes_t out(n), again(n);
            key_words = stack_search::left_by(secret, [&] { crypto::random::fill(out_view(out)); });
            out_words = stack_search::left_by(given, [&] { crypto::random::fill(out_view(again)); });
            predicted = again == expected;
        });
        t.join();
        EXPECT_EQ(values, aes() ? 15u * keys(n) : 2u * keys(n));
        EXPECT_TRUE(predicted);
        if (aes()) {
            EXPECT_EQ(key_words, 0u);
        }
        std::printf("[ residue  ] %s, %zu bytes: %zu of the keys' 16-byte values below the caller, %zu 16-byte blocks of the request's output\n",
                    aes() ? "AES" : "ChaCha20", n, key_words, out_words);
    }
}
#endif

#if defined(_WIN32)
// The declarations of src/crypto/detail/win_entropy.h against windows.h and
// bcrypt.h: the constant and the sizes, the functions one entity with the
// SDK's (a redeclaration of another type would not compile beside the SDK's
// headers at all), the generator and the clock answering through them.
// Written from the Windows documentation; not yet compiled with an SDK
// (UNTESTED): the run on the Windows machine names the SDK it checked.
namespace {
    namespace win = sgcl::crypto::detail::win;
    static_assert(win::BcryptUseSystemPreferredRng == BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    static_assert(sizeof(win::Ntstatus) == sizeof(NTSTATUS) && std::is_signed_v<NTSTATUS>);
    static_assert(sizeof(win::Ulong) == sizeof(ULONG) && sizeof(win::Ulonglong) == sizeof(ULONGLONG));
    static_assert(std::is_same_v<decltype(&win::BCryptGenRandom), decltype(&::BCryptGenRandom)>);
    static_assert(std::is_same_v<decltype(&win::GetTickCount64), decltype(&::GetTickCount64)>);
    static_assert(win::bcrypt_success(0) == BCRYPT_SUCCESS(0) && win::bcrypt_success(-1) == BCRYPT_SUCCESS(-1));
}

TEST(Crypto_Random, TheWindowsDeclarationsAreTheSdks) {
    EXPECT_EQ(&win::BCryptGenRandom, &::BCryptGenRandom);
    EXPECT_EQ(&win::GetTickCount64, &::GetTickCount64);
    unsigned char b[32] = {};
    EXPECT_TRUE(win::bcrypt_success(win::BCryptGenRandom(nullptr, b, win::Ulong(sizeof b), win::BcryptUseSystemPreferredRng)));
    const uint64_t a = drbg::drbg_system_clock();
    EXPECT_GE(drbg::drbg_system_clock(), a);
    EXPECT_EQ(a % 1000000u, 0u);   // milliseconds of the tick count, in nanoseconds
}
#endif

namespace {
    std::atomic<uint64_t> fake_now{0};

    uint64_t fake_clock() noexcept {
        return fake_now.load();
    }
}

TEST(Crypto_Random, ReseedAfterAMinute) {
    // a thread of its own, seeded on the fake clock
    fake_now = uint64_t(1000) * 1000000000u;
    drbg::drbg_clock = &fake_clock;
    uint64_t counts[4] = {};
    std::thread t([&counts] {
        (void)take_hex(1);
        DrbgState& s = state();
        counts[0] = s.reseeds;
        for (int i = 0; i < 3; ++i) {
            (void)take_hex(512);                    // refills (through the buffer), no time passed
        }
        counts[1] = s.reseeds;
        fake_now += drbg::drbg_reseed_ns - 1;
        (void)take_hex(600);
        counts[2] = s.reseeds;
        fake_now += 1;
        (void)take_hex(600);                        // a refill a minute on
        counts[3] = s.reseeds;
    });
    t.join();
    drbg::drbg_clock = &drbg::drbg_system_clock;
    EXPECT_EQ(counts[0], 1u);
    EXPECT_EQ(counts[1], 1u);
    EXPECT_EQ(counts[2], 1u);
    EXPECT_EQ(counts[3], 2u);
}

namespace {
    std::atomic<int> exits{0};
    std::atomic<bool> zeroed{false};
    std::atomic<bool> after_is_random{false};

    void on_exit(const void* p, size_t n) noexcept {
        auto b = static_cast<const unsigned char*>(p);
        auto s = static_cast<const DrbgState*>(p);
        bool z = n == sizeof(DrbgState) && s->status == DrbgState::dead;
        for (size_t i = 0; i < n; ++i) {
            if (i != offsetof(DrbgState, status)) {
                z = z && b[i] == 0;
            }
        }
        zeroed = z;
        // a call after the end: the system's bytes, the state left as it is
        unsigned char r[32] = {};
        crypto::random::fill(sgcl::span<byte>(reinterpret_cast<byte*>(r), 32));
        bool any = false;
        for (auto x : r) {
            any = any || x != 0;
        }
        after_is_random = any && s->pos == 0 && s->status == DrbgState::dead;
        ++exits;
    }
}

TEST(Crypto_Random, TheStateIsZeroedWhenTheThreadEnds) {
    exits = 0;   // nothing of an earlier run (--gtest_repeat) counted: pitfall 19
    zeroed = false;
    after_is_random = false;
    drbg::drbg_on_thread_exit = &on_exit;
    std::thread t([] {
        (void)take_hex(32);
    });
    t.join();
    drbg::drbg_on_thread_exit = nullptr;
    EXPECT_EQ(exits.load(), 1);
    EXPECT_TRUE(zeroed.load());
    EXPECT_TRUE(after_is_random.load());
}

#if !defined(_WIN32)
TEST(Crypto_Random, AForkedChildHasAStreamOfItsOwn) {
    (void)take_hex(1);
    int fds[2];
    ASSERT_EQ(::pipe(fds), 0);
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        unsigned char b[32];
        crypto::random::fill(sgcl::span<byte>(reinterpret_cast<byte*>(b), 32));
        (void)!::write(fds[1], b, 32);
        ::_exit(0);
    }
    // the parent's next 32 bytes: what the child would have had from the
    // state it copied
    bytes_t mine(32);
    crypto::random::fill(out_view(mine));
    unsigned char theirs[32] = {};
    size_t got = 0;
    while (got < 32) {
        ssize_t r = ::read(fds[0], theirs + got, 32 - got);
        if (r <= 0) {
            break;
        }
        got += size_t(r);
    }
    int status = 0;
    ::waitpid(child, &status, 0);
    ::close(fds[0]);
    ::close(fds[1]);
    ASSERT_EQ(got, 32u);
    EXPECT_NE(std::memcmp(mine.data(), theirs, 32), 0);
}

TEST(Crypto_Random, AnotherProcessIdSeedsAfresh) {
    // a fork that ran no atfork handler: the process id, at the next refill
    (void)take_hex(1);
    DrbgState& s = state();
    const uint64_t reseeds = s.reseeds;
    s.pid += 1;
    (void)take_hex(drbg::drbg_buffer_size);         // at least one refill
    EXPECT_EQ(s.reseeds, reseeds + 1);
    EXPECT_EQ(s.pid, int(::getpid()));
}

// A request over 1 KiB in the child of a fork that ran no atfork handler,
// where no page wiped the owner word (macOS, an old Linux kernel): its
// one-time key came from the buffer shared with the parent, so both gave
// the same output (review of P25, crypto-sym 2's larger half). The process
// id is compared before the key is taken: a state of another process's id
// seeds afresh first, though its buffer could still give the key
TEST(Crypto_Random, ALargeRequestOfAnotherProcessIdSeedsAfresh) {
    (void)take_hex(1);
    DrbgState& s = state();
    if (s.pos > drbg::drbg_buffer_size - 32) {
        (void)take_hex(drbg::drbg_buffer_size - s.pos);
        (void)take_hex(1);
    }
    ASSERT_LE(s.pos, drbg::drbg_buffer_size - 32);   // the key would come from the buffer, no refill
    const uint64_t reseeds = s.reseeds;
    s.pid += 1;
    (void)take_hex(drbg::drbg_large + 1);
    EXPECT_EQ(s.reseeds, reseeds + 1);
    EXPECT_EQ(s.pid, int(::getpid()));
    // the same process's id: no seed for a large request
    (void)take_hex(drbg::drbg_large + 1);
    EXPECT_EQ(s.reseeds, reseeds + 1);
}

// The owner word as a child of a fork that ran no atfork handlers finds it
// on Linux, where it lies in a MADV_WIPEONFORK page: zero. The very next
// call seeds afresh, before a byte of the buffer copied from the parent is
// given (audit crypto-sym 2: the bytes left in the buffer were given in
// both processes), and the word becomes the process's again
TEST(Crypto_Random, AWipedOwnerWordSeedsAfreshAtOnce) {
    (void)take_hex(1);
    DrbgState& s = state();
    ASSERT_EQ(s.status, DrbgState::seeded);
    if (s.pos > drbg::drbg_buffer_size - 32) {
        (void)take_hex(drbg::drbg_buffer_size - s.pos);
        (void)take_hex(1);
    }
    ASSERT_LE(s.pos, drbg::drbg_buffer_size - 32);
    // the 32 bytes the parent would give next
    bytes_t parents(s.buffer + s.pos, s.buffer + s.pos + 32);
    const uint64_t reseeds = s.reseeds;
    const uint64_t owner = drbg::drbg_owner().load();
    EXPECT_EQ(owner, s.owner);
    EXPECT_EQ(owner, uint64_t(uint32_t(::getpid())) + 1);
    drbg::drbg_owner().store(0);   // what the kernel gives the child
    bytes_t mine(32);
    crypto::random::fill(out_view(mine));
    EXPECT_EQ(s.reseeds, reseeds + 1);
    EXPECT_NE(hex(mine), hex(parents));
    EXPECT_EQ(drbg::drbg_owner().load(), owner);
    EXPECT_EQ(s.owner, owner);
    // and a word another process's (the atfork handler's work in a child): the same
    drbg::drbg_owner().store(owner + 1);
    (void)take_hex(1);
    EXPECT_EQ(s.reseeds, reseeds + 2);
    EXPECT_EQ(s.owner, owner + 1);
    drbg::drbg_owner().store(owner);
    (void)take_hex(1);
    EXPECT_EQ(s.owner, owner);
}
#endif

#if defined(__linux__)
// A raw fork, no atfork handler run (syscall(SYS_fork), as a sandbox's
// launcher makes one): the child's next 32 bytes are not the parent's.
// Before the fix both took them from the buffer they shared (audit
// crypto-sym 2). Linux only: the wipe-on-fork page is Linux's
TEST(Crypto_Random, ARawForkGivesTheChildAStreamOfItsOwn) {
    (void)take_hex(1);
    DrbgState& s = state();
    if (s.pos > drbg::drbg_buffer_size - 32) {
        (void)take_hex(drbg::drbg_buffer_size - s.pos);
        (void)take_hex(1);
    }
    int fds[2];
    ASSERT_EQ(::pipe(fds), 0);
    // clone with SIGCHLD alone is fork without the C library's handlers,
    // on every architecture (aarch64 has no fork system call)
    const long child = ::syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0);
    ASSERT_GE(child, 0);
    if (child == 0) {
        unsigned char b[32];
        crypto::random::fill(sgcl::slice<byte>(reinterpret_cast<byte*>(b), 32));
        (void)!::write(fds[1], b, 32);
        ::_exit(0);
    }
    bytes_t mine(32);
    crypto::random::fill(out_view(mine));
    unsigned char theirs[32] = {};
    size_t got = 0;
    while (got < 32) {
        ssize_t r = ::read(fds[0], theirs + got, 32 - got);
        if (r <= 0) {
            break;
        }
        got += size_t(r);
    }
    int status = 0;
    ::waitpid(pid_t(child), &status, 0);
    ::close(fds[0]);
    ::close(fds[1]);
    ASSERT_EQ(got, 32u);
    EXPECT_NE(std::memcmp(mine.data(), theirs, 32), 0);
}
#endif

TEST(Crypto_ConstantTime, Equal) {
    random_source r(21);
    for (size_t n = 0; n <= 70; ++n) {
        bytes_t a = r.bytes(n);
        bytes_t b = a;
        EXPECT_TRUE(crypto::constant_time::equal(view(a), view(b))) << n;
        for (size_t i = 0; i < n; ++i) {
            for (int bit = 0; bit < 8; ++bit) {
                b[i] ^= (unsigned char)(1 << bit);
                ASSERT_FALSE(crypto::constant_time::equal(view(a), view(b))) << n << " byte " << i << " bit " << bit;
                b[i] ^= (unsigned char)(1 << bit);
            }
        }
        bytes_t longer = a;
        longer.push_back(0);
        EXPECT_FALSE(crypto::constant_time::equal(view(a), view(longer)));
        EXPECT_FALSE(crypto::constant_time::equal(view(longer), view(a)));
    }
    // the forms that convert: an array (a digest), a vector
    auto d = crypto::sha256::of("abc");
    auto e = crypto::sha256::of("abc");
    EXPECT_TRUE(crypto::constant_time::equal(d, e));
    auto v = crypto::digest(crypto::hash_id::sha256, text_bytes("abc"));
    EXPECT_TRUE(crypto::constant_time::equal(d, v));
    EXPECT_FALSE(crypto::constant_time::equal(d, crypto::sha256::of("abd")));
}

TEST(Crypto_SecureZero, ZerosTheBuffer) {
    bytes_t secret = text("correct horse battery staple");
    crypto::secure_zero(out_view(secret));
    for (auto x : secret) {
        EXPECT_EQ(x, 0);
    }
    sgcl::array<byte, 32> key = crypto::sha256::of("k");
    crypto::secure_zero(key);
    for (auto x : key) {
        EXPECT_EQ(x, byte(0));
    }
    auto v = crypto::random::bytes(100);
    crypto::secure_zero(v);
    for (auto x : v) {
        EXPECT_EQ(x, byte(0));
    }
    crypto::secure_zero(sgcl::slice<byte>());   // nothing to zero
}

TEST(Crypto_Error, WordsAndCodes) {
    crypto::error e(crypto::errc::authentication);
    EXPECT_EQ(e.code(), crypto::errc::authentication);
    EXPECT_EQ(e.offset(), 0u);
    EXPECT_EQ(e.message(), "message authentication failed");
    crypto::error f(crypto::errc::malformed, 17);
    EXPECT_EQ(f.message(), "offset 17: malformed data");
    crypto::error g(crypto::errc::malformed, 4, "DER: length past the end");
    EXPECT_EQ(g.message(), "offset 4: DER: length past the end");
    crypto::error h(crypto::errc::unsupported, "curve secp256k1");
    EXPECT_EQ(h.message(), "curve secp256k1");
    EXPECT_EQ(f, crypto::error(crypto::errc::malformed, 17));
    EXPECT_FALSE(f == g);
    std::error_code c = crypto::errc::invalid_key;
    EXPECT_EQ(c.category().name(), std::string("crypto"));
    EXPECT_EQ(c.message(), "invalid key");
}
