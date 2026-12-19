//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::secret_bytes (secret.h): no copy, a move leaves the source
// empty, clone, resize keeping the prefix and zeroing what it adds and
// drops, equality; what it leaves in memory: the inline bytes of a
// destroyed object zeroed, every block zeroed before it is freed (the one a
// growth leaves too, seen through the allocator's probe); and no allocation
// at all up to 64 bytes (operator new counted on this thread). The secrets
// the module gives as secret_bytes (hkdf, pbkdf2, SHAKE, random::secret),
// the plaintexts it does not (an AEAD's open, rsa::decrypt_oaep: a
// vector<byte>), and read_secret.
#include <tests/crypto/digest_common.h>
#include <tests/common/temp_dir.h>

#include <src/crypto/detail/wiped.h>
#include <tests/crypto/freed_watch.h>
#include <tests/crypto/wiping_probe.h>
#include <sgcl/encoding/base32.h>
#include <sgcl/crypto/pkcs11.h>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <new>
#include <type_traits>
#include <vector>

using namespace crypto_test;

namespace {
    using crypto::secret_bytes;

    span<const std::byte> bytes_of(const std::string& t) {
        return span<const byte>(reinterpret_cast<const std::byte*>(t.data()), t.size());
    }

    static_assert(!std::is_copy_constructible_v<secret_bytes>);
    static_assert(!std::is_copy_assignable_v<secret_bytes>);
    static_assert(std::is_nothrow_move_constructible_v<secret_bytes>);
    static_assert(std::is_nothrow_move_assignable_v<secret_bytes>);
    static_assert(secret_bytes::inline_capacity == 64);

    void fill(secret_bytes& s, uint8_t v) {
        for (auto& b : s.as_span()) {
            b = std::byte(v);
        }
    }

    bool all(span<const std::byte> s, uint8_t v) {
        for (auto b : s) {
            if (b != std::byte(v)) {
                return false;
            }
        }
        return true;
    }

    // What the allocator's probe saw: each block as it went, zeroed or not
    struct Seen {
        size_t blocks = 0;
        size_t bytes = 0;
        bool all_zero = true;
    };

    Seen seen;

    void record(const void* block, size_t n) noexcept {
        const std::lock_guard<std::mutex> g(wiping_probe::lock());
        ++seen.blocks;
        seen.bytes += n;
        const auto* p = static_cast<const unsigned char*>(block);
        for (size_t i = 0; i < n; ++i) {
            if (p[i]) {
                seen.all_zero = false;
            }
        }
    }

    // The probe for a scope (wiping_probe.h: the collector settled first,
    // what was seen read under the lock)
    struct Probe {
        const wiping_probe::Hold hold{crypto::detail::WipingPolicy::probe, record, [] { seen = Seen{}; }};
    };
}

TEST(Crypto_SecretBytes, SizeZerosAndResize) {
    secret_bytes empty;
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(empty.size(), 0u);
    for (size_t n : {size_t(1), size_t(32), size_t(64), size_t(65), size_t(1000)}) {
        secret_bytes s(n);
        EXPECT_EQ(s.size(), n);
        EXPECT_TRUE(all(s.as_span(), 0)) << n;
    }
    // growth keeps the prefix and zeroes the new bytes; inline to a block and on
    secret_bytes s(10);
    fill(s, 0xA5);
    for (size_t n : {size_t(40), size_t(64), size_t(100), size_t(5000)}) {
        s.resize(n);
        ASSERT_EQ(s.size(), n);
        EXPECT_TRUE(all(s.as_span().subspan(0, 10), 0xA5)) << n;
        EXPECT_TRUE(all(s.as_span().subspan(10), 0)) << n;
    }
    // a shrink zeroes what it drops: grown again within the room, zeros
    s.resize(5);
    EXPECT_TRUE(all(s.as_span(), 0xA5));
    s.resize(10);
    EXPECT_TRUE(all(s.as_span().subspan(5), 0));
    secret_bytes small(8);
    fill(small, 0x11);
    small.resize(3);
    small.resize(8);
    EXPECT_TRUE(all(small.as_span().subspan(0, 3), 0x11));
    EXPECT_TRUE(all(small.as_span().subspan(3), 0));
}

TEST(Crypto_SecretBytes, MoveCloneAndEquality) {
    for (size_t n : {size_t(0), size_t(32), size_t(64), size_t(65), size_t(300)}) {
        secret_bytes a(n);
        fill(a, 0x5A);
        const std::byte* where = a.as_span().data();
        secret_bytes b = std::move(a);
        EXPECT_TRUE(a.empty()) << n;
        EXPECT_EQ(b.size(), n);
        EXPECT_TRUE(all(b.as_span(), 0x5A));
        if (n > 64) {
            EXPECT_EQ(b.as_span().data(), where) << "a block is passed on, not copied";
        }
        secret_bytes c = b.clone();
        EXPECT_TRUE(c == b);
        if (n) {
            EXPECT_NE(c.as_span().data(), b.as_span().data());
            c.as_span()[n - 1] = std::byte(0);
            EXPECT_FALSE(c == b);
        }
        secret_bytes d(3);
        d = std::move(b);
        EXPECT_TRUE(b.empty());
        EXPECT_EQ(d.size(), n);
    }
    secret_bytes x(4), y(5);
    EXPECT_FALSE(x == y);
    // taken where the module takes bytes
    secret_bytes key(32);
    fill(key, 7);
    const span<const std::byte> view = key.as_span();
    EXPECT_EQ(view.size(), 32u);
}

// A secret<N> copied by name into a secret_bytes (DESIGN 838), as
// secret_text(s) copies a text: the same bytes in a store of its own, the
// source unchanged; never an implicit conversion
TEST(Crypto_SecretBytes, FromASecretOfFixedLength) {
    static_assert(std::is_nothrow_constructible_v<secret_bytes, const crypto::secret<32>&>);
    static_assert(!std::is_convertible_v<const crypto::secret<32>&, secret_bytes>);
    auto key = crypto::ed25519::private_key::generate();
    const crypto::secret<32> seed = key.seed();
    secret_bytes b(seed);
    ASSERT_EQ(b.size(), 32u);
    EXPECT_EQ(std::memcmp(b.as_span().data(), seed.bytes().data(), 32), 0);
    EXPECT_NE(static_cast<const void*>(b.as_span().data()), static_cast<const void*>(seed.bytes().data()));
    EXPECT_TRUE(seed == key.seed());
    // a secret of 64 bytes: still inline, all of them copied
    const crypto::secret<64> whole = key.bytes();
    secret_bytes w(whole);
    ASSERT_EQ(w.size(), 64u);
    EXPECT_EQ(std::memcmp(w.as_span().data(), whole.bytes().data(), 64), 0);
}

// The fields of options that take a secret hold a secret_bytes by value
// (DESIGN 838): the options are move-only, as the secret is, and a field is
// set by name
TEST(Crypto_SecretBytes, SecretFieldsOfOptions) {
    static_assert(!std::is_copy_constructible_v<crypto::blake2_options> && std::is_nothrow_move_constructible_v<crypto::blake2_options>);
    static_assert(!std::is_copy_constructible_v<crypto::hpke::options> && std::is_nothrow_move_constructible_v<crypto::hpke::options>);
    static_assert(!std::is_copy_constructible_v<crypto::pkcs12::secret_entry> && std::is_move_constructible_v<crypto::pkcs12::secret_entry>);
    static_assert(std::is_same_v<decltype(crypto::blake2_options::key), secret_bytes>);
    static_assert(std::is_same_v<decltype(crypto::hpke::options::psk), secret_bytes>);
    static_assert(std::is_same_v<decltype(crypto::hpke::options::psk_id), secret_bytes>);
    static_assert(std::is_same_v<decltype(crypto::pkcs12::secret_entry::value), secret_bytes>);
    auto key = crypto::random::secret(32);
    crypto::blake2_options o{.key = key.clone()};
    EXPECT_TRUE(o.key == key);
    EXPECT_NE(static_cast<const void*>(o.key.as_span().data()), static_cast<const void*>(key.as_span().data()));
    // the same MAC as the key read where it lies: the options read their own copy
    const crypto::blake2_options moved = std::move(o);
    EXPECT_TRUE(o.key.empty());
    EXPECT_EQ(crypto::blake2s_128::of(key.as_span(), moved), crypto::blake2s_128::of(key.as_span(), {.key = key.clone()}));
}

TEST(Crypto_SecretBytes, InlineBytesZeroedByTheDestructor) {
    for (size_t n : {size_t(1), size_t(32), size_t(64)}) {
        alignas(secret_bytes) unsigned char storage[sizeof(secret_bytes)];
        std::memset(storage, 0, sizeof storage);   // no stale byte to look like the pattern
        auto* s = new (storage) secret_bytes(n);
        fill(*s, 0xA5);
        s->~secret_bytes();
        for (unsigned char c : storage) {
            ASSERT_NE(c, 0xA5) << n;
        }
    }
    // a move leaves the source's inline bytes zeroed
    alignas(secret_bytes) unsigned char storage[sizeof(secret_bytes)];
    std::memset(storage, 0, sizeof storage);
    auto* s = new (storage) secret_bytes(48);
    fill(*s, 0xA5);
    secret_bytes taken = std::move(*s);
    for (unsigned char c : storage) {
        ASSERT_NE(c, 0xA5);
    }
    s->~secret_bytes();
    EXPECT_TRUE(all(taken.as_span(), 0xA5));
}

TEST(Crypto_SecretBytes, EveryBlockZeroedBeforeItIsFreed) {
    {
        Probe probe;
        {
            secret_bytes s(200);
            fill(s, 0xA5);
        }
        EXPECT_EQ(wiping_probe::read(seen).blocks, 1u);
        EXPECT_EQ(wiping_probe::read(seen).bytes, 200u);
        EXPECT_TRUE(wiping_probe::read(seen).all_zero);
    }
    {
        // growth: the old block zeroed as it goes, then the new one
        Probe probe;
        {
            secret_bytes s(100);
            fill(s, 0xA5);
            s.resize(1000);
            EXPECT_EQ(wiping_probe::read(seen).blocks, 1u);
            EXPECT_TRUE(wiping_probe::read(seen).all_zero);
            fill(s, 0x3C);
        }
        EXPECT_EQ(wiping_probe::read(seen).blocks, 2u);
        EXPECT_EQ(wiping_probe::read(seen).bytes, 1100u);
        EXPECT_TRUE(wiping_probe::read(seen).all_zero);
    }
    {
        // a move frees nothing; move-assignment frees what it replaces, zeroed
        Probe probe;
        secret_bytes a(300), b(400);
        fill(a, 0xA5);
        fill(b, 0x5A);
        secret_bytes c = std::move(a);
        EXPECT_EQ(wiping_probe::read(seen).blocks, 0u);
        b = std::move(c);
        EXPECT_EQ(wiping_probe::read(seen).blocks, 1u);
        EXPECT_EQ(wiping_probe::read(seen).bytes, 400u);
        EXPECT_TRUE(wiping_probe::read(seen).all_zero);
        EXPECT_TRUE(all(b.as_span(), 0xA5));
    }
}

TEST(Crypto_SecretBytes, NoAllocationUpTo64Bytes) {
    std::vector<size_t> counts;
    for (size_t n : {size_t(16), size_t(32), size_t(48), size_t(64), size_t(65), size_t(1024)}) {
        begin_new_count();
        {
            secret_bytes s(n);
            fill(s, 1);
            secret_bytes t = std::move(s);
            (void)t;
        }
        counts.push_back(end_new_count());
    }
    EXPECT_EQ(counts, (std::vector<size_t>{0, 0, 0, 0, 1, 1}));
    // a clone of a small one allocates nothing either
    secret_bytes k(32);
    begin_new_count();
    {
        secret_bytes c = k.clone();
        (void)c;
    }
    EXPECT_EQ(end_new_count(), 0u);
}

TEST(Crypto_SecretBytes, TheSecretsOfTheModuleAreSecretBytes) {
    // what hkdf, pbkdf2, SHAKE and random::secret give:
    // no allocation up to 64 bytes, one plain block past them
    const std::string salt = "salt", ikm = "input keying material", info = "info";
    auto derive = [&](size_t n) {
        begin_new_count();
        {
            secret_bytes k = crypto::hkdf<crypto::sha256>::derive(bytes_of(salt), bytes_of(ikm), bytes_of(info), n);
            EXPECT_EQ(k.size(), n);
        }
        return end_new_count();
    };
    EXPECT_EQ(derive(32), 0u);
    EXPECT_EQ(derive(64), 0u);
    EXPECT_EQ(derive(1024), 1u);
    // the same bytes as the _to form
    secret_bytes k = crypto::hkdf<crypto::sha256>::derive(bytes_of(salt), bytes_of(ikm), bytes_of(info), 42);
    std::byte to[42];
    crypto::hkdf<crypto::sha256>::derive_to(span<byte>(to, 42), bytes_of(salt), bytes_of(ikm), bytes_of(info));
    EXPECT_EQ(std::memcmp(k.as_span().data(), to, 42), 0);
    secret_bytes p = crypto::pbkdf2<crypto::sha256>::derive(bytes_of(std::string("password")), bytes_of(salt), 2, 32);
    EXPECT_EQ(p.size(), 32u);
    secret_bytes s = crypto::shake256::of(bytes_of(std::string("abc")), 64);
    EXPECT_EQ(s.size(), 64u);
    secret_bytes r1 = crypto::random::secret(48), r2 = crypto::random::secret(48);
    EXPECT_EQ(r1.size(), 48u);
    EXPECT_FALSE(r1 == r2);
    // not a secret: an AEAD's plaintext and an OAEP message are the user's
    // data, a vector<byte>; a key unwrapped goes through open_to into a
    // secret_bytes of the program's
    static_assert(std::is_same_v<decltype(std::declval<crypto::chacha20_poly1305&>().open(slice<const std::byte>(), slice<const std::byte>())),
                                 expected<vector<std::byte>, crypto::error>>);
    static_assert(std::is_same_v<decltype(std::declval<crypto::xchacha20_poly1305&>().open_random(slice<const std::byte>())),
                                 expected<vector<std::byte>, crypto::error>>);
    static_assert(std::is_same_v<decltype(std::declval<crypto::rsa::private_key&>().decrypt_oaep(crypto::hash_id::sha256, slice<const std::byte>())),
                                 expected<vector<std::byte>, crypto::error>>);
    secret_bytes key = crypto::random::secret(32);
    crypto::chacha20_poly1305 aead(key);
    const std::string message = "a message of some length, but short";
    const std::string nonce = "123456789012";
    auto sealed = aead.seal(bytes_of(nonce), bytes_of(message));
    auto opened = aead.open(bytes_of(nonce), sealed);
    ASSERT_TRUE(opened);
    ASSERT_EQ(opened->size(), message.size());
    EXPECT_EQ(std::memcmp(opened->data(), message.data(), message.size()), 0);
    secret_bytes unwrapped(message.size());
    auto n = aead.open_to(unwrapped, bytes_of(nonce), sealed);
    ASSERT_TRUE(n);
    EXPECT_EQ(std::memcmp(unwrapped.as_span().data(), message.data(), message.size()), 0);
}

// A secret_bytes the program may write is taken where the module writes
// (an AEAD's open_to, RSA's decrypt_oaep_to, random::fill: a span<byte>)
// without as_span(); a const one, and one about to go (an rvalue, whose
// bytes no one would read), are not. It is read as a span<const byte> and
// never becomes a slice, which holds an owner a secret is not (DESIGN 826)
TEST(Crypto_SecretBytes, TakenAsTheOutput) {
    EXPECT_TRUE((std::is_convertible_v<secret_bytes&, span<std::byte>>));
    EXPECT_FALSE((std::is_convertible_v<const secret_bytes&, span<std::byte>>));
    EXPECT_FALSE((std::is_convertible_v<secret_bytes&&, span<std::byte>>));
    EXPECT_TRUE((std::is_convertible_v<secret_bytes&, span<const std::byte>>));
    EXPECT_TRUE((std::is_convertible_v<const secret_bytes&, span<const std::byte>>));
    EXPECT_TRUE((std::is_convertible_v<secret_bytes&&, span<const std::byte>>));
    EXPECT_FALSE((std::is_convertible_v<const secret_bytes&, slice<const std::byte>>));
    EXPECT_FALSE((std::is_convertible_v<secret_bytes&, slice<std::byte>>));
    // a key unwrapped with RSA-OAEP straight into one
    auto rsa = crypto::rsa::private_key::generate(2048);
    secret_bytes key(32);
    crypto::random::fill(key);
    auto wrapped = rsa.public_key().encrypt_oaep(crypto::hash_id::sha256, key);
    secret_bytes unwrapped(rsa.public_key().max_oaep_message_size(crypto::hash_id::sha256));
    auto n = rsa.decrypt_oaep_to(unwrapped, crypto::hash_id::sha256, wrapped);
    ASSERT_TRUE(n);
    unwrapped.resize(*n);
    EXPECT_TRUE(unwrapped == key);
}

TEST(Crypto_SecretBytes, ReadSecret) {
    const auto path = sgcl_test::temp_root() / "sgcl_read_secret_test.key";
    for (size_t n : {size_t(0), size_t(10), size_t(64), size_t(65), size_t(5000)}) {
        std::string content(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            content[i] = char('a' + i % 26);
        }
        {
            std::ofstream out(path, std::ios::binary);
            out << content;
        }
        auto s = crypto::read_secret(string(path.string()));
        ASSERT_TRUE(s) << n;
        ASSERT_EQ(s->size(), n);
        EXPECT_TRUE(n == 0 || std::memcmp(s->as_span().data(), content.data(), n) == 0) << n;
    }
    std::filesystem::remove(path);
    auto missing = crypto::read_secret("/nonexistent/sgcl/key");
    EXPECT_FALSE(missing);
}

// The text of an OTP secret, its base32, is the secret: otp_key::parse and
// to_string (now to_uri) left it in the std::string buffers they freed, a parameter's
// text after parse (zeroed only the cleaned copy) and the URI's buffer
// grown past the secret in to_string (audit crypto-sym 7). Every block
// freed on the thread during the two calls is read for the base32 text
// before it goes; the base32 of 40 bytes is 64 characters, past any string
// kept inline
TEST(Crypto_SecretBytes, OtpLeavesNoSecretTextInFreedMemory) {
    std::string b32;
    {
        unsigned char key[40];
        for (int i = 0; i < 40; ++i) {
            key[i] = (unsigned char)(i * 37 + 11);
        }
        sgcl::string t = sgcl::encoding::base32::standard.without_padding().encode(
            span<const byte>(reinterpret_cast<const std::byte*>(key), sizeof key));
        b32.assign(t.data(), t.size());
    }
    ASSERT_EQ(b32.size(), 64u);
    // the secret last, so that no later parameter writes over its text
    const std::string uri = "otpauth://totp/Example:alice@example.com?issuer=Example&algorithm=SHA256&digits=8&period=60&secret=" + b32;
    const sgcl::string text(uri.data(), uri.size());
    begin_freed_watch(b32.data(), b32.size());
    auto k = crypto::otp_key::parse(text);
    const size_t after_parse = freed_watch_count();
    crypto::secret_text back = k ? k->to_uri() : crypto::secret_text();
    const size_t after_to_uri = end_freed_watch() - after_parse;
    ASSERT_TRUE(k.has_value());
    EXPECT_EQ(k->secret.size(), 40u);
    EXPECT_NE(back.as_string_view().find(b32), std::string_view::npos);
    EXPECT_EQ(after_parse, 0u);
    EXPECT_EQ(after_to_uri, 0u);
}

// A PKCS #11 URI may carry the token's PIN as its pin-value (RFC 7512
// 2.4). from_uri takes the PIN as its parameter and never reads that
// attribute: the parser decoded every attribute's value into a std::string
// freed unzeroed, the PIN among them (DESIGN 968). Every block freed on the
// thread during the call is read for the PIN's text; a PIN of 40
// characters, past any string kept inline, and a module path that does not
// load, so that the call ends after the parse
TEST(Crypto_SecretBytes, Pkcs11UriLeavesNoPinValueInFreedMemory) {
    const std::string pin = "a-pin-of-forty-characters-0123456789abcd";
    ASSERT_EQ(pin.size(), 40u);
    const sgcl::string uri = sgcl::string("pkcs11:token=t;object=k;pin-value=" + pin + "?module-path=/nonexistent/sgcl/module.so");
    crypto_test::begin_freed_watch(pin.data(), pin.size());
    auto k = crypto::pkcs11::private_key::from_uri(uri, crypto::secret_text("1234").as_span(), {.allow_module_path = true});
    const size_t freed = crypto_test::end_freed_watch();
    EXPECT_FALSE(k.has_value());
    EXPECT_EQ(freed, 0u);
    // an attribute it does not read is still checked: a broken escape refuses the URI
    auto broken = crypto::pkcs11::private_key::from_uri(sgcl::string("pkcs11:object=k;pin-value=%zz?module-path=/nonexistent"),
                                                        crypto::secret_text("1234").as_span());
    ASSERT_FALSE(broken.has_value());
    EXPECT_EQ(broken.error().code(), crypto::errc::malformed);
}

namespace {
    bool all_zero_bytes(const void* p, size_t n) {
        const unsigned char* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; ++i) {
            if (b[i] != 0) {
                return false;
            }
        }
        return true;
    }
}

// crypto::detail::Wiped<T>: a trivially copyable value zeroed, a
// std::string zeroed to its capacity and left empty, its buffer kept
TEST(Crypto_SecretBytes, WipedLocals) {
    crypto::detail::Wiped<std::string> s;
    s->reserve(100);
    s->assign(80, 'k');   // into the reserved buffer
    s->resize(10);        // 70 of the secret's bytes past the size
    const size_t capacity = s->capacity();
    const char* buffer = s->data();   // read through after the wipe, nothing appended
    s.wipe();
    EXPECT_TRUE(s->empty());
    EXPECT_EQ(s->capacity(), capacity);   // the buffer kept
    ASSERT_EQ(s->data(), buffer);   // the same block (std::string keeps it through resize to the capacity and clear)
    EXPECT_TRUE(all_zero_bytes(buffer, capacity));   // every byte of it zeroed, the 70 past the size too
    crypto::detail::Wiped<crypto::sha512> h;
    h->update("a passphrase");
    EXPECT_FALSE(all_zero_bytes(&*h, sizeof(crypto::sha512)));
    h.wipe();
    EXPECT_TRUE(all_zero_bytes(&*h, sizeof(crypto::sha512)));
    struct Pair {
        uint64_t a, b;
    };
    crypto::detail::Wiped<Pair> pair(Pair{1, 2});
    EXPECT_EQ(pair->a + pair->b, 3u);
    pair.wipe();
    EXPECT_EQ(pair->a | pair->b, 0u);
}
