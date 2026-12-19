//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::age leaves no plaintext and no key in a block it lets go of
// (package 1426; RULES 3.6 b, 3.17; DESIGN 1040, 1405). Every path of the
// module that holds plaintext or key material in a buffer is run once and
// ended each way — close, its stream's error half-way, let go of without
// close and collected — and then the blocks are searched: every managed
// page in use at the gate after the cycle that swept the work's garbage
// (live objects, the blocks that cycle destroyed and freed, the slots
// earlier sweeps left with their old bytes; managed_scan.h), and every
// plain block operator new gave on this thread during the work and that
// was freed in it (freed_watch.h), or, for the keys, made inside the
// work, on any thread (the quarantine). The plaintext is the program's own
// in plain memory, random bytes keyed by a fresh seed with a marker of 16
// bytes no other byte of the process carries at every 256th byte, so a
// place of the marker is a stretch of the plaintext left behind; a buffer
// of the program's that held it (an async form's slice, a decrypt's
// result) is zeroed by the test before the search. The ciphertext holds no
// marker. Here, in tests_crypto, whose operator new keeps the freed-block
// watch.
//
// On 0b2250ce1 no key and no passphrase is left on any path. Plaintext
// is: the writer's sealer erased each sealed chunk from its buffer's front,
// which left that chunk's plaintext past size() in the block, and grew the
// buffer by doubling, which left the bytes of the block before in the old
// one; its close, its error and its destructor zeroed size() bytes alone.
// The reader's plaintext buffer was cleared after each chunk was handed out
// and freed at the end unzeroed, and the one-shot decrypt let a result that
// failed half-way go with the chunks it had opened. The tests of those
// three paths (TheWritersPlaintext, TheReadersPlaintextReadToItsEnd,
// ADecryptThatFailsHalfWay) stand on the decision of package 1426 whether
// age zeroes its working copies of plaintext; the others guard what was
// clean.
#include <sgcl/async.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/hkdf.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/io/stream.h>
#include <src/crypto/age_state.h>   // the format's parts, to derive the keys a file was made under
#include <tests/crypto/freed_watch.h>
#include <tests/expected_access.h>
#include <tests/managed_scan.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

using namespace sgcl;
using namespace sgcl::crypto;

namespace {
    using managed_scan::bytes_t;
    using phase = collector::stepper::phase;

    constexpr size_t Chunk = 64 * 1024;
    constexpr size_t Every = 256;   // a marker at every 256th byte of a plaintext

    uint64_t mix(uint64_t& s) noexcept {   // splitmix64
        uint64_t z = (s += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }

    uint64_t fresh_seed() {
        uint64_t s = 0;
        random::fill(span<byte>(reinterpret_cast<byte*>(&s), sizeof s));
        return s;
    }

    void wipe(void* p, size_t n) noexcept {
        sgcl::crypto::detail::secure_zero(p, n);
    }

    span<const byte> bytes_of(std::string_view s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // A plaintext of n bytes in plain memory, the program's own: random
    // bytes with the marker at every 256th byte
    struct Marked {
        std::vector<uint8_t> bytes;
        bytes_t marker;

        span<const byte> all() const {
            return span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size());
        }

        span<const byte> part(size_t at, size_t n) const {
            return all().subspan(at, std::min(n, bytes.size() - at));
        }
    };

    Marked marked(size_t n) {
        Marked m;
        uint64_t s = fresh_seed();
        m.marker.resize(16);
        for (size_t i = 0; i < 16; i += 8) {
            const uint64_t v = mix(s);
            std::memcpy(m.marker.data() + i, &v, 8);
        }
        m.marker[0] |= 0x80;
        m.bytes.resize(n);
        for (size_t i = 0; i < n; i += 8) {
            const uint64_t v = mix(s);
            std::memcpy(m.bytes.data() + i, &v, std::min<size_t>(8, n - i));
        }
        for (size_t at = 0; at + 16 <= n; at += Every) {
            std::memcpy(m.bytes.data() + at, m.marker.data(), 16);
        }
        return m;
    }

    struct Left {
        size_t managed = 0;   // places of the marker in the managed pages in use
        size_t freed = 0;     // plain blocks freed on this thread holding it
    };

    std::ostream& operator<<(std::ostream& o, const Left& l) {
        return o << "managed " << l.managed << " (stretches of 256 bytes), freed plain blocks " << l.freed;
    }

    // f run at the gate before a full cycle, so that the cycle sweeps the
    // garbage f leaves; the managed pages searched at the gate after the
    // sweep, where every block f let go of is destroyed and freed and its
    // bytes still lie where they were (a swept slot's, a freed range's:
    // TheSearchSeesWhatASweepFreed holds the search to both); the plain
    // blocks f gave and freed on this thread watched for the marker
    template<class F>
    Left left_after(const bytes_t& marker, F&& f) {
        Left left;
        collector::clear_stack();
        collector::force_collect(true);
        collector::force_collect(true);
        {
            collector::stepper s(true);
            s.advance_to(phase::start);
            crypto_test::begin_freed_watch(reinterpret_cast<const char*>(marker.data()), marker.size());
            off_frame([&] { f(); });
            left.freed = crypto_test::end_freed_watch();
            collector::clear_stack();
            s.advance_to(phase::swept);
            left.managed = managed_scan::occurrences(marker);
            s.finish_cycle();
        }
        collector::clear_stack();
        collector::force_collect(true);
        return left;
    }

    // The same for a set of keys f learns as it works (the patterns it
    // appends): how many of them lie in the managed pages after the sweep;
    // the plain blocks freed by any thread during f kept and searched for
    // them in every encoded form (the quarantine)
    struct KeysLeft {
        size_t managed = 0;
        crypto_test::quarantine_result freed;
    };

    template<class F>
    KeysLeft keys_left_after(std::vector<bytes_t>& keys, F&& f) {
        KeysLeft left;
        collector::clear_stack();
        collector::force_collect(true);
        collector::force_collect(true);
        {
            collector::stepper s(true);
            s.advance_to(phase::start);
            crypto_test::begin_quarantine();
            off_frame([&] { f(); });
            std::vector<crypto_test::quarantine_secret> list;
            for (const auto& k : keys) {
                list.push_back({k.data(), k.size()});
            }
            left.freed = crypto_test::end_quarantine(list.data(), list.size());
            collector::clear_stack();
            s.advance_to(phase::swept);
            left.managed = managed_scan::patterns_found(keys);
            s.finish_cycle();
        }
        collector::clear_stack();
        collector::force_collect(true);
        return left;
    }

    std::ostream& operator<<(std::ostream& o, const KeysLeft& l) {
        return o << "keys in managed pages " << l.managed << ", freed plain blocks holding one " << l.freed.with_secret << " (" << l.freed.form << ")";
    }

    // A program's sinks: one keeps nothing, one keeps the file, one fails
    // its write number fail_at (the header's is the first)
    struct Discard {
        using families = sgcl::families<io::family::writer>;

        expected<size_t, io::error> write(span<const byte> b) {
            return b.size();
        }
    };

    struct Keep {
        using families = sgcl::families<io::family::writer>;
        vector<byte> file;

        expected<size_t, io::error> write(span<const byte> b) {
            file.insert(file.end(), b.begin(), b.end());
            return b.size();
        }
    };

    struct FailingSink {
        using families = sgcl::families<io::family::writer>;
        int fail_at = 3;
        int writes = 0;
        vector<byte> file;

        expected<size_t, io::error> write(span<const byte> b) {
            if (++writes == fail_at) {
                return sgcl::unexpected(io::error(std::make_error_code(std::errc::io_error), string("sink write")));
            }
            file.insert(file.end(), b.begin(), b.end());
            return b.size();
        }
    };

    // An identity of a fresh key, the key kept beside it (on the stack of
    // the test) to derive what a file to it was made under
    struct Me {
        x25519::private_key key = x25519::private_key::generate();
        age::identity id{x25519::private_key::from_bytes(key.bytes().bytes()).value()};
        age::recipient to = id.to_recipient();
    };

    // The keys a file to me (or under passphrase) was made under, read
    // from its header: the file key, the payload key, the stanza's wrap key
    // and (X25519) the shared secret; appended to keys. False where the
    // header does not read
    bool keys_of(span<const byte> file, const Me* me, span<const byte> passphrase, std::vector<bytes_t>& keys) {
        namespace d = sgcl::crypto::age::detail;
        const auto* p = reinterpret_cast<const unsigned char*>(file.data());
        d::Header h;
        std::string why;
        if (d::read_header(p, file.size(), h, why) <= 0 || file.size() < h.size + 16 || h.stanzas.empty()) {
            return false;
        }
        unsigned char file_key[16];
        error e;
        const span<const d::StanzaAt> stanzas(h.stanzas.data(), h.stanzas.size());
        const int u = me ? d::Unwrapper::with_identity(me->id, p, stanzas, file_key, e) : d::Unwrapper::with_passphrase(passphrase, 30, p, stanzas, file_key, e);
        if (u != 1) {
            return false;
        }
        keys.emplace_back(file_key, file_key + 16);
        auto payload = hkdf<sha256>::derive(span<const byte>(file.data() + h.size, 16), span<const byte>(reinterpret_cast<const byte*>(file_key), 16),
                                            bytes_of("payload"), 32);
        keys.emplace_back(reinterpret_cast<const uint8_t*>(payload.as_span().data()), reinterpret_cast<const uint8_t*>(payload.as_span().data()) + 32);
        wipe(file_key, sizeof file_key);
        const d::StanzaView s(p, h.stanzas[0]);
        d::Bytes salt;
        if (me) {
            if (!d::unbase64(s[1], salt) || salt.size() != 32) {
                return false;
            }
            auto z = me->key.shared_secret(x25519::public_key::from_bytes(span<const byte>(reinterpret_cast<const byte*>(salt.data()), 32)).value());
            if (!z) {
                return false;
            }
            keys.emplace_back(reinterpret_cast<const uint8_t*>(z->bytes().data()), reinterpret_cast<const uint8_t*>(z->bytes().data()) + 32);
            const auto pub = me->key.public_key().bytes();
            salt.insert(salt.end(), reinterpret_cast<const unsigned char*>(pub.data()), reinterpret_cast<const unsigned char*>(pub.data()) + 32);
            auto wrap = hkdf<sha256>::derive(span<const byte>(reinterpret_cast<const byte*>(salt.data()), 64), z->bytes(), bytes_of(d::x25519_label), 32);
            keys.emplace_back(reinterpret_cast<const uint8_t*>(wrap.as_span().data()), reinterpret_cast<const uint8_t*>(wrap.as_span().data()) + 32);
        } else {
            if (!d::unbase64(s[1], salt) || salt.size() != 16) {
                return false;
            }
            auto wrap = d::scrypt_key(passphrase, salt.data(), d::work_factor(s[2]));
            keys.emplace_back(reinterpret_cast<const uint8_t*>(wrap.as_span().data()), reinterpret_cast<const uint8_t*>(wrap.as_span().data()) + 32);
        }
        return true;
    }

    // The scalar of my identity, as the key holds it
    void add_identity(const Me& me, std::vector<bytes_t>& keys) {
        auto b = me.key.bytes();
        keys.emplace_back(reinterpret_cast<const uint8_t*>(b.bytes().data()), reinterpret_cast<const uint8_t*>(b.bytes().data()) + 32);
    }

    // The offset of a byte inside the third chunk of a file of a plaintext
    // of n bytes (n past two chunks)
    size_t in_third_chunk(size_t file_size, size_t n) {
        const size_t chunks = n == 0 ? 1 : (n + Chunk - 1) / Chunk;
        const size_t head = file_size - n - chunks * 16;   // the header and the nonce
        return head + 2 * (Chunk + 16) + 100;
    }

    // read() into the program's buffer until most bytes, the end or an error
    expected<size_t, io::error> read_to(const age::reader& r, std::vector<uint8_t>& out, size_t most) {
        size_t got = 0;
        for (;;) {
            auto n = r.read(span<byte>(reinterpret_cast<byte*>(out.data()), out.size()));
            if (!n || *n == 0) {
                return n;
            }
            got += *n;
            if (got >= most) {
                return n;
            }
        }
    }

    template<class H>
    auto state_of(const H& h) {
        return sgcl::detail::HandleWord::word(h);
    }

    constexpr size_t Plain = 3 * Chunk + 5000;   // three chunks and a short last one
}

// The search finds what a cycle swept: a managed buffer of a page's slot
// and one of a range of pages, both let go of holding the marker, are found
// at the gate after the sweep; a plain block freed holding it is counted
TEST(CryptoAgeLeftNowhere, TheSearchSeesWhatASweepFreed) {
    const Marked m = marked(16);
    auto put = [&](byte* p, size_t n) {
        for (size_t at = 0; at + 16 <= n; at += 4096) {
            std::memcpy(p + at, m.marker.data(), 16);
        }
    };
    const Left left = left_after(m.marker, [&] {
        tracked_ptr<array<byte, 4096>> slot = make_tracked<array<byte, 4096>>();
        put(slot->data(), slot->size());
        vector<byte> range;   // a buffer of a range of pages
        sgcl::detail::VectorOverwrite::resize(range, 3 * Chunk);
        put(range.data(), range.size());
        slot = nullptr;
        vector<byte>().swap(range);
        void* plain = ::operator new(4096);   // a call, not a new-expression: never elided
        std::memcpy(static_cast<uint8_t*>(plain) + 100, m.marker.data(), 16);
        asm volatile("" : : "r"(plain) : "memory");
        ::operator delete(plain);
    });
    EXPECT_EQ(left.managed, size_t(1 + 3 * Chunk / 4096)) << left;
    EXPECT_EQ(left.freed, 1u) << left;
}

// The writer's plaintext: written in pieces of 1000 bytes (the sealer's
// buffer grown from the first piece), in one write, through async_write
// from the program's managed copy (zeroed by the program after), with a
// sink that fails its third write half-way, and let go of without close.
// On 0b2250ce1 every one left plaintext (236 to 500 stretches of 256
// bytes). This test stands on the decision of package 1426 whether age
// zeroes its working copies of plaintext
TEST(CryptoAgeLeftNowhere, TheWritersPlaintext) {
    const Me me;
    {
        const Marked m = marked(Plain);
        const Left left = left_after(m.marker, [&] {
            tracked_ptr<Discard> sink = make_tracked<Discard>();
            const age::writer w(io::writer(sink), me.to);
            for (size_t at = 0; at < Plain; at += 1000) {
                ASSERT_TRUE(w.write(m.part(at, 1000)).has_value());
            }
            ASSERT_TRUE(w.close().has_value());
        });
        EXPECT_EQ(left.managed, 0u) << "closed, written in pieces of 1000 bytes: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    {
        const Marked m = marked(Plain);
        const Left left = left_after(m.marker, [&] {
            tracked_ptr<Discard> sink = make_tracked<Discard>();
            const age::writer w(io::writer(sink), me.to);
            ASSERT_TRUE(w.write(m.all()).has_value());
            ASSERT_TRUE(w.close().has_value());
        });
        EXPECT_EQ(left.managed, 0u) << "closed, written at once: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    {
        const Marked m = marked(Plain);
        const Left left = left_after(m.marker, [&] {
            vector<byte> copy(m.all().begin(), m.all().end());   // the program's own, zeroed by it after the writes
            tracked_ptr<Discard> sink = make_tracked<Discard>();
            const age::writer w(io::writer(sink), me.to);
            for (size_t at = 0; at < Plain; at += 40000) {
                const size_t n = std::min<size_t>(40000, Plain - at);
                ASSERT_TRUE(w.async_write(copy.as_slice().subslice(at, n)).wait().has_value());
            }
            ASSERT_TRUE(w.async_close().wait().has_value());
            wipe(copy.data(), copy.size());
        });
        EXPECT_EQ(left.managed, 0u) << "closed, async writes of 40000 bytes: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    {
        const Marked m = marked(Plain);
        const Left left = left_after(m.marker, [&] {
            tracked_ptr<FailingSink> sink = make_tracked<FailingSink>();
            const age::writer w(io::writer(sink), me.to);
            bool failed = false;
            for (size_t at = 0; at < Plain && !failed; at += 1000) {
                failed = !w.write(m.part(at, 1000)).has_value();
            }
            EXPECT_TRUE(failed);
            EXPECT_FALSE(w.close().has_value());
        });
        EXPECT_EQ(left.managed, 0u) << "its sink failing half-way: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    {
        const Marked m = marked(Plain);
        weak_ptr<age::detail::WriterState> state;
        const Left left = left_after(m.marker, [&] {
            tracked_ptr<Discard> sink = make_tracked<Discard>();
            const age::writer w(io::writer(sink), me.to);
            for (size_t at = 0; at < Plain; at += 1000) {
                ASSERT_TRUE(w.write(m.part(at, 1000)).has_value());
            }
            state = weak_ptr<age::detail::WriterState>(state_of(w));
        });
        EXPECT_TRUE(state.expired()) << "the writer left was not swept: the search proves nothing";
        EXPECT_EQ(left.managed, 0u) << "let go of without close and collected: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    async::scheduler::stop();
}

// The reader's plaintext where it is clean on 0b2250ce1: a file damaged in
// its third chunk read to the error (the chunk that does not open is
// zeroed where it was written, over the chunk before), closed half-way, and
// let go of half-way without close (both zero the whole chunk held)
TEST(CryptoAgeLeftNowhere, TheReadersPlaintextBeforeItsEnd) {
    const Me me;
    std::vector<uint8_t> out(4096);   // the program's, given before the watch
    {
        const Marked m = marked(Plain);
        const Left left = left_after(m.marker, [&] {
            vector<byte> file = age::encrypt(m.all(), me.to);
            file[in_third_chunk(file.size(), Plain)] ^= byte(1);
            io::buffer in(file);
            const age::reader r(io::reader(in), me.id);
            EXPECT_FALSE(read_to(r, out, SIZE_MAX).has_value());
        });
        EXPECT_EQ(left.managed, 0u) << "a damaged third chunk: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    {
        const Marked m = marked(Plain);
        const Left left = left_after(m.marker, [&] {
            io::buffer in(age::encrypt(m.all(), me.to));
            const age::reader r(io::reader(in), me.id);
            ASSERT_TRUE(read_to(r, out, 100000).has_value());
            ASSERT_TRUE(r.close().has_value());
        });
        EXPECT_EQ(left.managed, 0u) << "closed half-way: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    {
        const Marked m = marked(Plain);
        weak_ptr<age::detail::ReaderState> state;
        const Left left = left_after(m.marker, [&] {
            io::buffer in(age::encrypt(m.all(), me.to));
            const age::reader r(io::reader(in), me.id);
            ASSERT_TRUE(read_to(r, out, 100000).has_value());
            state = weak_ptr<age::detail::ReaderState>(state_of(r));
        });
        EXPECT_TRUE(state.expired()) << "the reader left was not swept: the search proves nothing";
        EXPECT_EQ(left.managed, 0u) << "let go of half-way without close and collected: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    wipe(out.data(), out.size());
}

// The reader's plaintext read to its end, by read() into the program's
// plain buffer and by async_read into its managed block (zeroed by the
// program after): the chunks already handed out are left in no block the
// reader lets go of. On 0b2250ce1 its buffer was cleared after each chunk
// and freed unzeroed at the read that answered the end (a chunk of 64 KiB
// found). This case stands on the decision of package 1426 whether age
// zeroes its working copies of plaintext
TEST(CryptoAgeLeftNowhere, TheReadersPlaintextReadToItsEnd) {
    const Me me;
    std::vector<uint8_t> out(4096);   // the program's, given before the watch
    {
        const Marked m = marked(Plain);
        const Left left = left_after(m.marker, [&] {
            io::buffer in(age::encrypt(m.all(), me.to));
            const age::reader r(io::reader(in), me.id);
            auto end = read_to(r, out, SIZE_MAX);
            ASSERT_TRUE(end.has_value());
            EXPECT_EQ(*end, 0u);
        });
        EXPECT_EQ(left.managed, 0u) << "read() to its end: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    {
        const Marked m = marked(Plain);
        const Left left = left_after(m.marker, [&] {
            io::buffer in(age::encrypt(m.all(), me.to));
            const age::reader r(io::reader(in), me.id);
            tracked_ptr<array<byte, 4096>> block = make_tracked<array<byte, 4096>>();
            for (;;) {
                auto n = r.async_read(slice<byte>(block, block->data(), block->size())).wait();
                ASSERT_TRUE(n.has_value());
                if (*n == 0) {
                    break;
                }
            }
            wipe(block->data(), block->size());
        });
        EXPECT_EQ(left.managed, 0u) << "async_read to its end: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    wipe(out.data(), out.size());
    async::scheduler::stop();
}

// The one-call forms: encrypt (binary and armored) reads the program's
// plaintext and copies it nowhere; decrypt's result is the program's (zeroed
// by it) and holds the only copy
TEST(CryptoAgeLeftNowhere, TheOneCallForms) {
    const Me me;
    {
        const Marked m = marked(Plain);
        const Left left = left_after(m.marker, [&] {
            vector<byte> binary = age::encrypt(m.all(), me.to);
            vector<byte> armored = age::encrypt(m.all(), me.to, {.armor = true});
            EXPECT_GT(binary.size(), Plain);
            EXPECT_GT(armored.size(), Plain);
        });
        EXPECT_EQ(left.managed, 0u) << "encrypt: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    for (bool armored : {false, true}) {
        const Marked m = marked(Plain);
        const vector<byte> file = age::encrypt(m.all(), me.to, {.armor = armored});
        const Left left = left_after(m.marker, [&] {
            auto back = age::decrypt(file, me.id);
            ASSERT_TRUE(back.has_value());
            EXPECT_EQ(back->size(), Plain);
            wipe(back->data(), back->size());
        });
        EXPECT_EQ(left.managed, 0u) << (armored ? "decrypt, armored: " : "decrypt: ") << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
}

// The one-call decrypt of a file damaged in its third chunk leaves nothing
// of the two chunks it opened before it. On 0b2250ce1 its result was let go
// of with them (two chunks found). This case stands on the decision of
// package 1426 whether age zeroes its working copies of plaintext
TEST(CryptoAgeLeftNowhere, ADecryptThatFailsHalfWay) {
    const Me me;
    const Marked m = marked(Plain);
    vector<byte> file = age::encrypt(m.all(), me.to);
    file[in_third_chunk(file.size(), Plain)] ^= byte(1);
    const Left left = left_after(m.marker, [&] {
        EXPECT_FALSE(age::decrypt(file, me.id).has_value());
    });
    EXPECT_EQ(left.managed, 0u) << "decrypt of a damaged third chunk: " << left;
    EXPECT_EQ(left.freed, 0u) << left;
}

// The passphrase forms: the passphrase (the program's, on its stack) and
// the plaintext, through the writer, the reader, the one-call forms, a
// wrong passphrase and a work factor past the most allowed
TEST(CryptoAgeLeftNowhere, ThePassphraseForms) {
    const Marked pw = marked(32);   // the passphrase: the marker and 16 random bytes
    const span<const byte> pass = pw.all();
    const Marked m = marked(Plain);
    vector<byte> file;
    {
        const Left left = left_after(pw.marker, [&] {
            tracked_ptr<Keep> sink = make_tracked<Keep>();
            const age::writer w = age::writer::with_passphrase(io::writer(sink), pass, 2);
            ASSERT_TRUE(w.write(m.all()).has_value());
            ASSERT_TRUE(w.close().has_value());
            file = sink->file;
        });
        EXPECT_EQ(left.managed, 0u) << "the passphrase, writer::with_passphrase: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    {
        const Left left = left_after(pw.marker, [&] {
            io::buffer in(file);
            const age::reader r = age::reader::with_passphrase(io::reader(in), pass);
            auto all = r.read_all();
            ASSERT_TRUE(all.has_value());
            EXPECT_EQ(all->size(), Plain);
            wipe(all->data(), all->size());
        });
        EXPECT_EQ(left.managed, 0u) << "the passphrase, reader::with_passphrase: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    {
        const Left left = left_after(pw.marker, [&] {
            vector<byte> sealed = age::encrypt_with_passphrase(m.all(), pass, {.work_factor = 2});
            auto back = age::decrypt_with_passphrase(sealed, pass);
            ASSERT_TRUE(back.has_value());
            wipe(back->data(), back->size());
            EXPECT_FALSE(age::decrypt_with_passphrase(sealed, bytes_of("another passphrase")).has_value());
            vector<byte> costly = age::encrypt_with_passphrase(bytes_of("x"), pass, {.work_factor = 3});
            EXPECT_FALSE(age::decrypt_with_passphrase(costly, pass, 2).has_value());   // past the most allowed: refused before the work
        });
        EXPECT_EQ(left.managed, 0u) << "the passphrase, the one-call forms: " << left;
        EXPECT_EQ(left.freed, 0u) << left;
    }
    async::scheduler::stop();
}

// The keys — the file key, the payload key, the stanza's wrap key, the
// X25519 shared secret, the identity's scalar — after a writer closed, a
// writer whose sink failed, a writer let go of without close, a reader at
// its end, closed half-way and let go of half-way, the one-call forms and
// the passphrase's
TEST(CryptoAgeLeftNowhere, TheKeys) {
    const Me me;
    const Marked m = marked(Plain);
    auto check = [&](const char* what, auto&& f) {
        std::vector<bytes_t> keys;
        const KeysLeft left = keys_left_after(keys, [&] { f(keys); });
        EXPECT_GE(keys.size(), 4u) << what << ": the keys not derived";
        EXPECT_EQ(left.managed, 0u) << what << ": " << left;
        EXPECT_EQ(left.freed.with_secret, 0u) << what << ": " << left;
        EXPECT_EQ(left.freed.missed, 0u) << what;
    };
    {
        // the search finds a key where it lies in the form it is searched
        // in: the payload key in an open writer's sealer, the identity's
        // scalar in a reader that has not read its header yet
        tracked_ptr<Keep> sink = make_tracked<Keep>();
        const age::writer w(io::writer(sink), me.to);
        ASSERT_TRUE(w.write(m.part(0, 10)).has_value());   // the header written
        std::vector<bytes_t> keys;
        ASSERT_TRUE(keys_of(sink->file, &me, {}, keys));
        EXPECT_EQ(managed_scan::patterns_found({keys[1]}), 1u);
        io::buffer in(sink->file);
        const age::reader r(io::reader(in), me.id);
        std::vector<bytes_t> scalar;
        add_identity(me, scalar);
        EXPECT_EQ(managed_scan::patterns_found(scalar), 1u);
        ASSERT_TRUE(w.close().has_value());
        ASSERT_TRUE(r.close().has_value());
    }
    check("a writer closed", [&](std::vector<bytes_t>& keys) {
        tracked_ptr<Keep> sink = make_tracked<Keep>();
        const age::writer w(io::writer(sink), me.to);
        ASSERT_TRUE(w.write(m.all()).has_value());
        ASSERT_TRUE(w.close().has_value());
        ASSERT_TRUE(keys_of(sink->file, &me, {}, keys));
    });
    check("a writer whose sink failed", [&](std::vector<bytes_t>& keys) {
        tracked_ptr<FailingSink> sink = make_tracked<FailingSink>();
        sink->fail_at = 2;   // the second piece's: the header and the first chunk written
        const age::writer w(io::writer(sink), me.to);
        EXPECT_FALSE(w.write(m.all()).has_value());
        ASSERT_TRUE(keys_of(sink->file, &me, {}, keys));
    });
    {
        weak_ptr<age::detail::WriterState> state;
        check("a writer let go of without close", [&](std::vector<bytes_t>& keys) {
            tracked_ptr<Keep> sink = make_tracked<Keep>();
            const age::writer w(io::writer(sink), me.to);
            ASSERT_TRUE(w.write(m.all()).has_value());
            ASSERT_TRUE(keys_of(sink->file, &me, {}, keys));
            state = weak_ptr<age::detail::WriterState>(state_of(w));
        });
        EXPECT_TRUE(state.expired()) << "the writer left was not swept: the search proves nothing";
    }
    const vector<byte> file = age::encrypt(m.all(), me.to);
    check("a reader at its end", [&](std::vector<bytes_t>& keys) {
        add_identity(me, keys);
        io::buffer in(file);
        const age::reader r(io::reader(in), me.id);
        auto all = r.read_all();
        ASSERT_TRUE(all.has_value());
        ASSERT_TRUE(keys_of(file, &me, {}, keys));
    });
    check("a reader closed half-way", [&](std::vector<bytes_t>& keys) {
        add_identity(me, keys);
        io::buffer in(file);
        const age::reader r(io::reader(in), me.id);
        byte some[4096];
        ASSERT_TRUE(r.read(span<byte>(some, sizeof some)).has_value());
        ASSERT_TRUE(r.close().has_value());
        wipe(some, sizeof some);
        ASSERT_TRUE(keys_of(file, &me, {}, keys));
    });
    {
        weak_ptr<age::detail::ReaderState> state;
        check("a reader let go of half-way", [&](std::vector<bytes_t>& keys) {
            add_identity(me, keys);
            io::buffer in(file);
            const age::reader r(io::reader(in), me.id);
            byte some[4096];
            ASSERT_TRUE(r.read(span<byte>(some, sizeof some)).has_value());
            wipe(some, sizeof some);
            ASSERT_TRUE(keys_of(file, &me, {}, keys));
            state = weak_ptr<age::detail::ReaderState>(state_of(r));
        });
        EXPECT_TRUE(state.expired()) << "the reader left was not swept: the search proves nothing";
    }
    check("encrypt and decrypt", [&](std::vector<bytes_t>& keys) {
        add_identity(me, keys);
        vector<byte> sealed = age::encrypt(m.all(), me.to);
        auto back = age::decrypt(sealed, me.id);
        ASSERT_TRUE(back.has_value());
        ASSERT_TRUE(keys_of(sealed, &me, {}, keys));
    });
    const Marked pw = marked(32);
    check("the passphrase's forms", [&](std::vector<bytes_t>& keys) {
        vector<byte> sealed = age::encrypt_with_passphrase(m.all(), pw.all(), {.work_factor = 2});
        auto back = age::decrypt_with_passphrase(sealed, pw.all());
        ASSERT_TRUE(back.has_value());
        io::buffer in(sealed);
        const age::reader r = age::reader::with_passphrase(io::reader(in), pw.all());
        ASSERT_TRUE(r.read_all().has_value());
        ASSERT_TRUE(keys_of(sealed, nullptr, pw.all(), keys));
        keys.push_back(pw.marker);   // the passphrase itself
    });
    async::scheduler::stop();
}
