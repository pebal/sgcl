//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::secret_text (secret.h, DESIGN 761): the text form of a secret on
// the storage of secret_bytes. Its boundaries (empty, one byte, 64, 65, a
// long text, a moved-from object, clear() twice, a NUL inside a view, a
// literal read to its first NUL); the explicit copy both ways (an aggregate,
// an optional, a vector and a class with a defaulted copy holding one are
// copied; the object alone only by name: `secret_text b = a;`, a by-value
// call with an lvalue and `return s;` of a reference are refused, checked
// through the traits of copy-initialization); what it leaves in memory
// (every block zeroed before it is freed, seen through the wiping policy's
// probe; no allocation up to 64 bytes, operator new counted by
// secret_bytes.cpp's replacement); [REDACTED] through txt::format and slog
// under a key the redaction list does not name; into_bytes handing the
// block over without a copy; equality in constant time under a
// dudect-style look (ecc_dudect.cpp's method; noise, so DISABLED_, run by
// hand). The families it does not declare are tests/crypto/families.cpp's.
#include <tests/types.h>
#include <tests/common/own_new_probe.h>
#include <tests/crypto/wiping_probe.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/hkdf.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/io/stream.h>
#include <sgcl/slog/logger.h>
#include <sgcl/txt/format.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <type_traits>
#include <vector>

using namespace sgcl;

namespace {
    using crypto::secret_text;
    using crypto::secret_bytes;

    static_assert(sizeof(secret_text) == sizeof(secret_bytes));
    static_assert(secret_text::inline_capacity == 64);

    // The copy exists, by name: an aggregate's implicit copy and
    // clone() use it. Copy-initialization — `secret_text b = a;`, an
    // lvalue passed by value, `return s;` of a reference — is refused:
    // the constructor is explicit, so the type does not convert from a
    // reference to itself
    static_assert(std::is_copy_constructible_v<secret_text>);
    static_assert(std::is_nothrow_copy_constructible_v<secret_text>);
    static_assert(std::is_nothrow_copy_assignable_v<secret_text>);
    static_assert(std::is_nothrow_move_constructible_v<secret_text>);
    static_assert(std::is_nothrow_move_assignable_v<secret_text>);
    static_assert(!std::is_convertible_v<const secret_text&, secret_text>);
    static_assert(!std::is_convertible_v<secret_text&, secret_text>);
    static_assert(requires(const secret_text& s) { secret_text(s); s.clone(); });
    // the constructors that take text: a literal implicitly, a view by name only, nullptr never
    static_assert(std::is_convertible_v<const char (&)[6], secret_text>);
    static_assert(std::is_constructible_v<secret_text, string_view>);
    static_assert(!std::is_convertible_v<string_view, secret_text>);
    static_assert(!std::is_constructible_v<secret_text, std::nullptr_t>);
    static_assert(!std::is_convertible_v<const char*, secret_text>);   // a pointer only by name, through the view (to its NUL)
    static_assert(std::is_constructible_v<secret_text, const char*>);
    static_assert(std::is_constructible_v<secret_text, secret_bytes&&>);
    static_assert(!std::is_constructible_v<secret_text, const secret_bytes&>);
    // nothing of it reaches a string, a slice or a hash without a line that says so
    static_assert(!std::is_constructible_v<string, const secret_text&>);
    static_assert(!std::is_convertible_v<const secret_text&, string_view>);
    static_assert(!std::is_convertible_v<const secret_text&, slice<const byte>>);
    static_assert(!std::is_constructible_v<string_slice, const secret_text&>);
    static_assert(!std::is_default_constructible_v<std::hash<secret_text>>);
    static_assert(!std::three_way_comparable<secret_text>);
    static_assert(std::equality_comparable<secret_text>);

    size_t by_value(secret_text s) {
        return s.size();
    }

    template<class T>
    concept PassesByValue = requires(T& s) { by_value(s); };

    template<class T>
    concept PassesByValueMoved = requires(T& s) { by_value(std::move(s)); by_value(T("x")); by_value(s.clone()); };

    // an lvalue by value: refused; a temporary and a moved one pass
    static_assert(!PassesByValue<secret_text>);
    static_assert(PassesByValueMoved<secret_text>);

    // The shape of an options struct of the library after the migration
    // (DESIGN 761): copied as a whole, the secret inside with it
    struct Options {
        string user;
        secret_text password;
        int retries = 0;
    };

    // The shape of http::client: a defaulted copy over an optional of
    // credentials, held by value in other structs
    struct Credentials {
        string user;
        secret_text password;
    };

    struct Client {
        Client() = default;
        Client(const Client&) = default;
        Client& operator=(const Client&) = default;
        optional<Credentials> creds;
    };

    struct Holder {
        Client client;
        int timeout = 0;
    };

    static_assert(std::is_copy_constructible_v<Options> && std::is_copy_assignable_v<Options>);
    static_assert(std::is_copy_constructible_v<Client> && std::is_copy_constructible_v<Holder>);
    static_assert(std::is_copy_constructible_v<optional<secret_text>>);

    std::string text_of(size_t n) {
        std::string t(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            t[i] = char('a' + i % 26);
        }
        return t;
    }

    bool same(const secret_text& s, const std::string& t) {
        return s.size() == t.size() && (t.empty() || std::memcmp(s.as_string_view().data(), t.data(), t.size()) == 0);
    }

    // What the wiping policy's probe saw: each block as it went, zeroed or not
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

    std::string text_of(const io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }
}

TEST(Crypto_SecretText, Boundaries) {
    secret_text empty;
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(empty.size(), 0u);
    EXPECT_EQ(empty.as_string_view().size(), 0u);
    EXPECT_EQ(empty.as_span().size(), 0u);
    EXPECT_TRUE(empty.bytes().empty());
    EXPECT_TRUE(empty == secret_text());
    EXPECT_TRUE(empty.equals(""));
    EXPECT_FALSE(empty.equals("a"));
    EXPECT_TRUE(empty.clone().empty());
    secret_text from_empty_view{string_view()};
    EXPECT_TRUE(from_empty_view.empty());
    for (size_t n : {size_t(1), size_t(63), size_t(64), size_t(65), size_t(100), size_t(5000)}) {
        const std::string t = text_of(n);
        secret_text s{string_view(t)};
        ASSERT_EQ(s.size(), n);
        EXPECT_FALSE(s.empty());
        EXPECT_TRUE(same(s, t)) << n;
        EXPECT_EQ(s.as_span().size(), n);
        EXPECT_EQ(static_cast<const void*>(s.as_span().data()), static_cast<const void*>(s.as_string_view().data()));
        EXPECT_EQ(s.bytes().size(), n);
        EXPECT_EQ(static_cast<const void*>(s.bytes().as_span().data()), static_cast<const void*>(s.as_string_view().data()));
        EXPECT_TRUE(s.equals(string_view(t)));
        EXPECT_FALSE(s.equals(string_view(t).substr(0, n - 1)));
        std::string other = t;
        other[n - 1] = '#';
        EXPECT_FALSE(s.equals(string_view(other)));
        EXPECT_FALSE(s == secret_text{string_view(other)});
        other = t;
        other[0] = '#';
        EXPECT_FALSE(s == secret_text{string_view(other)});
        EXPECT_TRUE(s == s);
        EXPECT_TRUE(s == secret_text{string_view(t)});
        // a move leaves the source empty and takes the block, not a copy of it
        const void* where = s.as_span().data();
        secret_text moved = std::move(s);
        EXPECT_TRUE(s.empty()) << n;
        EXPECT_EQ(s.size(), 0u);
        EXPECT_TRUE(s.as_string_view().empty());
        EXPECT_TRUE(same(moved, t));
        if (n > secret_text::inline_capacity) {
            EXPECT_EQ(moved.as_span().data(), where) << "a block is passed on";
        }
        // the moved-from object works as an empty one: compared, cleared, assigned
        EXPECT_TRUE(s == secret_text());
        EXPECT_FALSE(s == moved);
        s.clear();
        EXPECT_TRUE(s.empty());
        s = "again";
        EXPECT_TRUE(s.equals("again"));
        secret_text target{string_view("to be replaced")};
        target = std::move(moved);
        EXPECT_TRUE(moved.empty());
        EXPECT_TRUE(same(target, t));
        // clear(): zeroed and empty, twice the same
        target.clear();
        EXPECT_TRUE(target.empty());
        EXPECT_EQ(target.size(), 0u);
        target.clear();
        EXPECT_TRUE(target.empty());
        EXPECT_TRUE(target == secret_text());
        target = secret_text{string_view(t)};
        EXPECT_TRUE(same(target, t));
    }
}

TEST(Crypto_SecretText, ANulInsideAndALiteralReadToItsFirstNul) {
    // a view keeps its NUL: it is a byte of the text
    const std::string with_nul("ab\0cd", 5);
    secret_text v{string_view(with_nul)};
    EXPECT_EQ(v.size(), 5u);
    EXPECT_TRUE(same(v, with_nul));
    EXPECT_TRUE(v.equals(string_view(with_nul)));
    EXPECT_FALSE(v.equals("ab"));
    // a literal is read to its first NUL, or to its end without one
    secret_text literal("ab\0cd");
    EXPECT_EQ(literal.size(), 2u);
    EXPECT_TRUE(literal.equals("ab"));
    EXPECT_FALSE(literal == v);
    const char array[4] = {'w', 'x', 'y', 'z'};   // no NUL at all
    secret_text whole(array);
    EXPECT_EQ(whole.size(), 4u);
    EXPECT_TRUE(whole.equals("wxyz"));
    const char padded[8] = {'p', 'q', '\0', '\0', '\0', '\0', '\0', '\0'};
    secret_text short_one(padded);
    EXPECT_EQ(short_one.size(), 2u);
    secret_text none("");
    EXPECT_TRUE(none.empty());
    // assigned from a literal, as a designated initializer does
    Options o{.user = "alice", .password = "correct horse battery staple"};
    EXPECT_EQ(o.password.size(), 28u);
    o.password = "changed";
    EXPECT_TRUE(o.password.equals("changed"));
    o.password = secret_text{string_view(std::string("from a std::string"))};
    EXPECT_TRUE(o.password.equals("from a std::string"));
    string s("from a string");
    o.password = secret_text(s);   // a string converts to the view; the secret is spelled
    EXPECT_TRUE(o.password.equals("from a string"));
    std::string std_s("from a std::string too");
    o.password = secret_text(std_s);
    EXPECT_TRUE(o.password.equals("from a std::string too"));
}

TEST(Crypto_SecretText, CopiedWithTheStructThatHoldsIt) {
    for (size_t n : {size_t(0), size_t(7), size_t(64), size_t(65), size_t(300)}) {
        const std::string t = text_of(n);
        Options o{.user = "alice", .password = secret_text{string_view(t)}, .retries = 3};
        Options copy = o;   // the aggregate's implicit copy direct-initializes the secret
        EXPECT_TRUE(same(copy.password, t)) << n;
        EXPECT_TRUE(copy.password == o.password);
        if (n) {
            EXPECT_NE(copy.password.as_span().data(), o.password.as_span().data()) << "its own storage";
        }
        Options assigned;
        assigned = o;
        EXPECT_TRUE(same(assigned.password, t));
        copy.password = "other";
        EXPECT_FALSE(copy.password == o.password);
        EXPECT_TRUE(same(o.password, t)) << "the original untouched";
        // the object alone, by name
        secret_text c = o.password.clone();
        EXPECT_TRUE(c == o.password);
        secret_text d(o.password);
        EXPECT_TRUE(d == o.password);
        secret_text e;
        e = o.password;
        EXPECT_TRUE(e == o.password);
        e = e;   // onto itself: unchanged
        EXPECT_TRUE(e == o.password);
        // optional, vector, a class with a defaulted copy, a struct holding it
        optional<secret_text> maybe = secret_text{string_view(t)};
        optional<secret_text> maybe_copy = maybe;
        ASSERT_TRUE(maybe_copy.has_value());
        EXPECT_TRUE(*maybe_copy == *maybe);
        vector<Options> many;   // sgcl's: Options holds a string, a tracked word (RULES 3.1)
        many.push_back(o);
        many.push_back(o);
        many.reserve(100);   // a reallocation copies or moves every element
        EXPECT_TRUE(same(many[1].password, t));
        vector<Options> many_copy = many;
        EXPECT_TRUE(same(many_copy[0].password, t));
        vector<secret_text> secrets;
        secrets.push_back(secret_text{string_view(t)});
        secrets.push_back(o.password.clone());
        secrets.emplace_back("a literal");
        vector<secret_text> secrets_copy = secrets;
        ASSERT_EQ(secrets_copy.size(), 3u);
        EXPECT_TRUE(secrets_copy[0] == secrets[0]);
        EXPECT_TRUE(secrets_copy[2].equals("a literal"));
        Holder h;
        h.client.creds = Credentials{.user = "bob", .password = secret_text{string_view(t)}};
        Holder h2 = h;
        ASSERT_TRUE(h2.client.creds.has_value());
        EXPECT_TRUE(h2.client.creds->password == h.client.creds->password);
        EXPECT_EQ(h2.client.creds->user, "bob");
    }
}

TEST(Crypto_SecretText, FromSecretBytesAndIntoBytes) {
    for (size_t n : {size_t(0), size_t(32), size_t(64), size_t(65), size_t(2000)}) {
        const std::string t = text_of(n);
        secret_bytes b(n);
        if (n) {
            std::memcpy(b.as_span().data(), t.data(), n);
        }
        const void* where = b.as_span().data();
        secret_text s(std::move(b));   // taken over
        EXPECT_TRUE(b.empty()) << n;
        EXPECT_TRUE(same(s, t));
        if (n > secret_text::inline_capacity) {
            EXPECT_EQ(static_cast<const void*>(s.as_span().data()), where) << "no copy";
        }
        // and back: the storage handed over, the object left empty
        secret_bytes back = std::move(s).into_bytes();
        EXPECT_TRUE(s.empty());
        EXPECT_EQ(back.size(), n);
        if (n > secret_text::inline_capacity) {
            EXPECT_EQ(static_cast<const void*>(back.as_span().data()), where) << "no copy";
        }
        EXPECT_TRUE(n == 0 || std::memcmp(back.as_span().data(), t.data(), n) == 0);
        // the bytes where the module takes bytes: hkdf over the password's bytes, the same as over the view's bytes
        secret_text pw{string_view(t)};
        auto k1 = crypto::hkdf<crypto::sha256>::derive(slice<const byte>(), pw.bytes(), slice<const byte>(), 32);
        auto k2 = crypto::hkdf<crypto::sha256>::derive(span<const byte>(), span<const byte>(reinterpret_cast<const byte*>(t.data()), t.size()),
                                                        slice<const byte>(), 32);
        EXPECT_TRUE(k1 == k2);
    }
}

TEST(Crypto_SecretText, EveryBlockZeroedBeforeItIsFreed) {
    const std::string t = text_of(200);
    {
        // the destructor
        Probe probe;
        {
            secret_text s{string_view(t)};
        }
        EXPECT_EQ(wiping_probe::read(seen).blocks, 1u);
        EXPECT_EQ(wiping_probe::read(seen).bytes, 200u);
        EXPECT_TRUE(wiping_probe::read(seen).all_zero);
    }
    {
        // the block is of exactly the text's length past the inline 64 bytes: 65 bytes take a block of 65,
        // not the doubling's 128 (the review of 2026-10-26, F1: 128 before SmallVector::assign)
        Probe probe;
        {
            secret_text s{string_view(text_of(65))};
        }
        EXPECT_EQ(wiping_probe::read(seen).blocks, 1u);
        EXPECT_EQ(wiping_probe::read(seen).bytes, 65u);
        EXPECT_TRUE(wiping_probe::read(seen).all_zero);
    }
    {
        // clear(): the block zeroed and freed at once, the object empty
        Probe probe;
        secret_text s{string_view(t)};
        s.clear();
        EXPECT_EQ(wiping_probe::read(seen).blocks, 1u);
        EXPECT_EQ(wiping_probe::read(seen).bytes, 200u);
        EXPECT_TRUE(wiping_probe::read(seen).all_zero);
        EXPECT_TRUE(s.empty());
        s.clear();
        EXPECT_EQ(wiping_probe::read(seen).blocks, 1u) << "nothing more to free";
    }
    {
        // a copy: its own block, both zeroed when they go; a copy-assignment zeroes what it replaces
        Probe probe;
        {
            secret_text a{string_view(t)};
            secret_text b(a);
            secret_text c{string_view(text_of(300))};
            c = a;
            EXPECT_EQ(wiping_probe::read(seen).blocks, 1u);
            EXPECT_EQ(wiping_probe::read(seen).bytes, 300u);
            EXPECT_TRUE(wiping_probe::read(seen).all_zero);
        }
        EXPECT_EQ(wiping_probe::read(seen).blocks, 4u);
        EXPECT_EQ(wiping_probe::read(seen).bytes, 900u);
        EXPECT_TRUE(wiping_probe::read(seen).all_zero);
    }
    {
        // a move frees nothing; a move-assignment frees what it replaces, zeroed
        Probe probe;
        secret_text a{string_view(t)};
        secret_text b{string_view(text_of(400))};
        secret_text c = std::move(a);
        EXPECT_EQ(wiping_probe::read(seen).blocks, 0u);
        b = std::move(c);
        EXPECT_EQ(wiping_probe::read(seen).blocks, 1u);
        EXPECT_EQ(wiping_probe::read(seen).bytes, 400u);
        EXPECT_TRUE(wiping_probe::read(seen).all_zero);
        EXPECT_TRUE(same(b, t));
    }
    // the inline bytes of a destroyed object are zeroed too: two texts of the same length, made and destroyed at
    // the same address, leave the same bytes behind, so no byte of either text stays. (The object keeps a pointer
    // to its own inline buffer, the storage's address: searching the storage for 'a' fails whenever that address
    // holds the byte 0x61.)
    for (size_t n : {size_t(1), size_t(32), size_t(64)}) {
        alignas(secret_text) unsigned char storage[sizeof(secret_text)];
        unsigned char after[2][sizeof(secret_text)];
        for (int k = 0; k < 2; ++k) {
            const std::string text(n, k == 0 ? 'a' : 'b');
            std::memset(storage, 0, sizeof storage);
            auto* s = new (storage) secret_text{string_view(text)};
            EXPECT_NE(std::search(storage, storage + sizeof storage, text.begin(), text.end()), storage + sizeof storage) << n;
            s->~secret_text();
            std::memcpy(after[k], storage, sizeof storage);
        }
        EXPECT_EQ(std::memcmp(after[0], after[1], sizeof storage), 0) << n;
    }
}

TEST(Crypto_SecretText, NoAllocationUpTo64Bytes) {
    std::vector<size_t> counts;
    for (size_t n : {size_t(1), size_t(16), size_t(32), size_t(64), size_t(65), size_t(1024)}) {
        const std::string t = text_of(n);
        own_new_probe::meter m;
        {
            secret_text s{string_view(t)};
            secret_text moved = std::move(s);
            secret_text copy(moved);
            EXPECT_TRUE(copy == moved);
        }
        m.stop();
        counts.push_back(m.allocations());
    }
    EXPECT_EQ(counts, (std::vector<size_t>{0, 0, 0, 0, 2, 2}));   // the object and its copy, past 64 bytes
    // a literal of 64 characters allocates nothing either
    own_new_probe::meter m;
    {
        secret_text s("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        EXPECT_EQ(s.size(), 64u);
    }
    m.stop();
    EXPECT_EQ(m.allocations(), 0u);
}

TEST(Crypto_SecretText, RedactedInEveryTextForm) {
    secret_text s("hunter2");
    EXPECT_EQ(txt::format("{}", s).str(), "[REDACTED]");
    EXPECT_EQ(txt::format("<{:>12}>", s).str(), "<[REDACTED]>");   // no width, no fill: the text is the redaction
    Options o{.user = "alice", .password = "hunter2"};
    EXPECT_EQ(txt::format("{} {}", o.user, o.password).str(), "alice [REDACTED]");
    // slog: under a key the redaction list does not name (pw_text) and with no list at all
    io::buffer out;
    slog::logger(slog::options{.out = out}).info("login", "user", "alice", "pw_text", s);
    std::string line = text_of(out);
    EXPECT_NE(line.find("pw_text=[REDACTED]"), std::string::npos) << line;
    EXPECT_EQ(line.find("hunter2"), std::string::npos) << line;
    out.clear();
    slog::logger(slog::options{.out = out, .redact = {}}).info("login", "pw_text", s);
    line = text_of(out);
    EXPECT_NE(line.find("pw_text=[REDACTED]"), std::string::npos) << line;
    EXPECT_EQ(line.find("hunter2"), std::string::npos) << line;
    out.clear();
    slog::logger(slog::options{.out = out, .json = true, .redact = {}}).info("login", "pw_text", s);
    line = text_of(out);
    EXPECT_NE(line.find("\"pw_text\":\"[REDACTED]\""), std::string::npos) << line;
    EXPECT_EQ(line.find("hunter2"), std::string::npos) << line;
}

namespace {
    struct Welch {
        double n[2] = {}, mean[2] = {}, m2[2] = {};

        void add(int c, double x) {
            n[c] += 1;
            double d = x - mean[c];
            mean[c] += d / n[c];
            m2[c] += d * (x - mean[c]);
        }

        double t() const {
            double v0 = m2[0] / (n[0] - 1), v1 = m2[1] / (n[1] - 1);
            return (mean[0] - mean[1]) / std::sqrt(v0 / n[0] + v1 / n[1]);
        }
    };

    // The method of ecc_dudect.cpp: two classes of inputs run interleaved
    // in a random order, each run timed, Welch's t over the times below
    // the 90th percentile. Class 0: the same text (equal); class 1: the
    // same buffer with its first byte changed in place (one buffer, so
    // that the classes differ in nothing but that byte: no placement in
    // the cache tells them apart), where a compare that stops at the first
    // difference would return at once. 64 KiB, so that a compare takes
    // microseconds against the clock's 41 ns ticks
    template<class Op>
    double dudect(size_t samples, Op op) {
        std::string in = text_of(64 * 1024);
        std::mt19937 r(42);
        std::vector<int> cls(samples);
        for (auto& c : cls) {
            c = int(r() & 1);
        }
        std::vector<double> times(samples);
        for (size_t i = 0; i < samples; ++i) {
            in[0] = cls[i] ? '#' : 'a';
            auto t0 = std::chrono::steady_clock::now();
            op(string_view(in));
            times[i] = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
        }
        std::vector<double> sorted = times;
        std::nth_element(sorted.begin(), sorted.begin() + samples * 9 / 10, sorted.end());
        double cut = sorted[samples * 9 / 10];
        Welch w;
        for (size_t i = 0; i < samples; ++i) {
            if (times[i] < cut) {
                w.add(cls[i], times[i]);
            }
        }
        return w.t();
    }
}

// Noise, so not run by ctest (as the other dudect tests of the module):
//   tests_crypto --gtest_also_run_disabled_tests --gtest_filter='Crypto_SecretText.DISABLED_*'
TEST(Crypto_SecretText, DISABLED_DudectEquality) {
    const secret_text s{string_view(text_of(64 * 1024))};
    volatile bool sink = false;
    double t_eq = dudect(20000, [&](string_view in) {
        secret_text o{in};
        sink = (s == o);
    });
    std::printf("dudect secret_text ==: t = %.2f\n", t_eq);
    EXPECT_LT(std::fabs(t_eq), 10.0);
    double t_equals = dudect(20000, [&](string_view in) { sink = s.equals(in); });
    std::printf("dudect secret_text equals: t = %.2f\n", t_equals);
    EXPECT_LT(std::fabs(t_equals), 10.0);
}
