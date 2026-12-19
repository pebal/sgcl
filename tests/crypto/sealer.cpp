//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::sealer (sgcl/crypto/sealer.h): every format against an oracle
// written apart from the library (tests/crypto/sealer_oracle.py: HKDF and
// HMAC from Python's hashlib and hmac, ChaCha20-Poly1305 of RFC 8439 and
// HChaCha20 by hand, checked against RFC 8439 §2.8.2 and the XChaCha draft's
// §2.2.1 vectors when written) both ways: sealed data, signed and sealed
// tokens, streams, exported key sets, the key id; then the rules: the
// purpose, every byte changed, rotation and retirement, an unknown key id,
// the expiry by a manual clock, the token's text, streams cut, reordered and
// rewrapped, the import's limits, the keyring, and that the keys never lie in
// managed memory. seal_stream over an out that fails after its first bytes,
// what it leaves opened here and by the oracle (inventory 1273).
#include <tests/common/text_bytes.h>
#include <sgcl/crypto.h>
#include <sgcl/crypto/sealer.h>
#include <sgcl/async/timer.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <tests/common/temp_dir.h>
#include <tests/common/memory_meter.h>
#include <tests/managed_scan.h>
#include <tests/source_root.h>
#if !defined(_WIN32)
#include <tests/common/capped_run.h>
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <type_traits>
#include <unistd.h>
#include <vector>

using namespace sgcl;
using crypto::sealer;

namespace {
    std::string hex(span<const byte> b) {
        auto s = encoding::hex::encode(b);
        return std::string(s.data(), s.size());
    }

    std::string hex_of(const std::string& s) {
        return hex(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
    }

    std::vector<uint8_t> unhex(const std::string& s) {
        std::vector<uint8_t> out(s.size() / 2);
        for (size_t i = 0; i < out.size(); ++i) {
            out[i] = uint8_t(std::stoi(s.substr(2 * i, 2), nullptr, 16));
        }
        return out;
    }

    span<const byte> bytes(const std::vector<uint8_t>& v) {
        return span<const byte>(reinterpret_cast<const byte*>(v.data()), v.size());
    }

    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    std::string text(const string& s) {
        return std::string(s.data(), s.size());
    }

    std::string run(const std::string& cmd) {
        std::string out;
        FILE* p = ::popen((cmd + " 2>&1").c_str(), "r");
        if (!p) {
            return out;
        }
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) {
            out.append(buf, n);
        }
        ::pclose(p);
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
            out.pop_back();
        }
        return out;
    }

    bool have_python() {
        static const bool yes = std::system("command -v python3 > /dev/null 2>&1") == 0;
        return yes;
    }

    std::string oracle(const std::string& args) {
        return run("python3 -I '" + (source_root() / "tests/crypto/sealer_oracle.py").string() + "' " + args);
    }

    const std::vector<uint8_t> Key1 = unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    const std::vector<uint8_t> Key2 = unhex("a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebf");

    sealer of(const std::vector<uint8_t>& k) {
        return *sealer::from_key(bytes(k));
    }

    std::vector<uint8_t> mixed(size_t n, uint32_t seed) {
        std::mt19937 g(seed);
        std::vector<uint8_t> v(n);
        for (size_t i = 0; i < n; ++i) {
            v[i] = (i / 4096) % 2 ? uint8_t('a' + i % 7) : uint8_t(g());   // noise next to repeats
        }
        return v;
    }

    expected<void, io::error> seal_stream(const sealer& s, const std::vector<uint8_t>& data, io::buffer& out, const std::string& purpose) {
        io::buffer in(bytes(data));
        return s.seal_stream(in, out, string(purpose));
    }

    expected<std::vector<uint8_t>, io::error> open_stream(const sealer& s, span<const byte> data, const std::string& purpose) {
        io::buffer in(kept_bytes(data)), out;   // the buffer keeps its bytes: a copy with its owner
        auto r = s.open_stream(in, out, string(purpose));
        if (!r) {
            return unexpected<io::error>(r.error());
        }
        auto d = out.data();
        return std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(d.data()), reinterpret_cast<const uint8_t*>(d.data()) + d.size());
    }

    std::vector<uint8_t> vec(const slice<const byte>& d) {
        return std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(d.data()), reinterpret_cast<const uint8_t*>(d.data()) + d.size());
    }
}

// --- the oracle, both ways ----------------------------------------------------

TEST(Sealer, SealedDataAgainstTheOracle) {
    if (!have_python()) {
        GTEST_SKIP() << "no python3";
    }
    auto s = of(Key1);
    EXPECT_EQ(std::to_string(s.keys()[0].id), oracle("id " + hex(bytes(Key1))));
    for (size_t n : {size_t(0), size_t(1), size_t(63), size_t(64), size_t(65), size_t(1000)}) {
        const auto data = mixed(n, uint32_t(n));
        // ours, opened by the oracle
        auto sealed = s.seal(bytes(data), string("session"));
        EXPECT_EQ(oracle("open " + hex(bytes(Key1)) + " " + hex_of("session") + " " + hex(sealed)), "ok " + hex(bytes(data))) << n;
        EXPECT_EQ(oracle("open " + hex(bytes(Key1)) + " " + hex_of("reset-link") + " " + hex(sealed)), "fail") << n;
        // the oracle's, opened here
        const std::string nonce = "000102030405060708090a0b0c0d0e0f1011121314151617";
        auto theirs = unhex(oracle("seal " + hex(bytes(Key1)) + " " + hex_of("session") + " " + nonce + " " + (n ? hex(bytes(data)) : "\"\"")));
        auto back = s.open(bytes(theirs), string("session"));
        ASSERT_TRUE(back) << n << " " << back.error().message().as_string_view();
        EXPECT_EQ(vec(back->as_slice()), data);
        EXPECT_EQ(s.open_secret(bytes(theirs), string("session"))->size(), n);
    }
}

TEST(Sealer, TokensAgainstTheOracle) {
    if (!have_python()) {
        GTEST_SKIP() << "no python3";
    }
    auto s = of(Key1);
    for (const std::string payload : {std::string(), std::string("user=7"), std::string(3000, 'x')}) {
        // signed: ours read by the oracle, which writes the same token for its expiry
        auto t = s.sign_token(string(payload), string("login"), std::chrono::minutes(5));
        auto r = oracle("verify-token " + hex(bytes(Key1)) + " " + hex_of("login") + " " + text(t));
        ASSERT_EQ(r.substr(0, 3), "ok ") << r;
        const std::string expiry = r.substr(3, r.find(' ', 3) - 3);
        EXPECT_EQ(r.substr(r.find(' ', 3) + 1), hex_of(payload));
        EXPECT_EQ(oracle("sign-token " + hex(bytes(Key1)) + " " + hex_of("login") + " " + expiry + " " + (payload.empty() ? "\"\"" : hex_of(payload))), text(t));
        EXPECT_EQ(oracle("verify-token " + hex(bytes(Key1)) + " " + hex_of("logon") + " " + text(t)), "fail");
        // sealed: both ways
        auto st = s.seal_token(string(payload), string("login"), std::chrono::minutes(5));
        auto o = oracle("open-token " + hex(bytes(Key1)) + " " + hex_of("login") + " " + text(st));
        ASSERT_EQ(o.substr(0, 3), "ok ") << o;
        EXPECT_EQ(o.substr(o.find(' ', 3) + 1), hex_of(payload));
        auto theirs = oracle("seal-token " + hex(bytes(Key1)) + " " + hex_of("login") + " 000102030405060708090a0b0c0d0e0f1011121314151617 " + expiry + " " +
                             (payload.empty() ? "\"\"" : hex_of(payload)));
        auto opened = s.open_token(string(theirs), string("login"));
        ASSERT_TRUE(opened) << opened.error().message().as_string_view();
        EXPECT_EQ(text(*opened), payload);
        auto verified = s.verify_token(t, string("login"));
        ASSERT_TRUE(verified);
        EXPECT_EQ(text(*verified), payload);
    }
}

TEST(Sealer, StreamsAgainstTheOracle) {
    if (!have_python()) {
        GTEST_SKIP() << "no python3";
    }
    sgcl_test::TempDir dir;
    auto s = of(Key2);
    for (size_t n : {size_t(0), size_t(1), size_t(65536), size_t(65537), size_t(3 * 65536 + 100)}) {
        const auto data = mixed(n, uint32_t(7 + n));
        io::buffer out;
        ASSERT_TRUE(seal_stream(s, data, out, "backup"));
        const auto sealed = vec(out.data());
        EXPECT_EQ(sealed.size(), sealer::stream_header_size + n + 16 * (n / 65536 + (n % 65536 || n == 0 ? 1 : 0))) << n;
        const auto in_path = dir.path() / "ours.bin", out_path = dir.path() / "plain.bin", data_path = dir.path() / "data.bin", theirs_path = dir.path() / "theirs.bin";
        std::ofstream(in_path, std::ios::binary).write(reinterpret_cast<const char*>(sealed.data()), std::streamsize(sealed.size()));
        EXPECT_EQ(oracle("open-stream " + hex(bytes(Key2)) + " " + hex_of("backup") + " '" + in_path.string() + "' '" + out_path.string() + "'"), "ok") << n;
        std::ifstream f(out_path, std::ios::binary);
        std::vector<uint8_t> plain((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        EXPECT_EQ(plain, data) << n;
        // the oracle's, opened here
        std::ofstream(data_path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        oracle("seal-stream " + hex(bytes(Key2)) + " " + hex_of("backup") + " " + std::string(64, '5') + " " + std::string(48, '6') + " '" + data_path.string() + "' '" +
               theirs_path.string() + "'");
        std::ifstream g(theirs_path, std::ios::binary);
        std::vector<uint8_t> theirs((std::istreambuf_iterator<char>(g)), std::istreambuf_iterator<char>());
        auto back = open_stream(s, bytes(theirs), "backup");
        ASSERT_TRUE(back) << n << " " << back.error().path().as_string_view();
        EXPECT_EQ(*back, data) << n;
    }
}

TEST(Sealer, ExportAgainstTheOracle) {
    if (!have_python()) {
        GTEST_SKIP() << "no python3";
    }
    sgcl_test::TempDir dir;
    auto s = of(Key1).rotate().rotate();
    const auto wk = unhex(std::string(64, '7'));
    auto t = s.export_keys(bytes(wk));
    const auto path = dir.path() / "keys.json";
    std::ofstream(path) << text(t);
    auto lines = oracle("export-open " + hex(bytes(wk)) + " '" + path.string() + "'");
    auto keys = s.keys();
    ASSERT_EQ(keys.size(), 3u);
    EXPECT_NE(lines.find(std::to_string(keys[0].id) + " " + std::to_string(keys[0].created.unix_milli())), std::string::npos) << lines;
    EXPECT_NE(lines.find(" primary"), std::string::npos);
    EXPECT_NE(lines.find(hex(bytes(Key1))), std::string::npos) << "the first key, sealed";
    EXPECT_EQ(lines.find("fail"), std::string::npos);
}

// --- the rules ----------------------------------------------------------------

TEST(Sealer, PurposeAndEveryByte) {
    auto s = sealer::generate();
    const std::string msg = "a short message";
    auto sealed = s.seal(bytes(msg), string("session"));
    ASSERT_EQ(sealed.size(), 1 + 4 + 24 + msg.size() + 16);
    EXPECT_EQ(s.open(sealed, string("reset-link")).error().code(), crypto::errc::authentication);
    EXPECT_EQ(s.open(sealed, string("")).error().code(), crypto::errc::authentication);
    for (size_t i = 0; i < sealed.size(); ++i) {
        auto bad = sealed;
        bad[i] ^= byte(0x01);
        auto r = s.open(bad, string("session"));
        ASSERT_FALSE(r) << i;
        EXPECT_EQ(r.error().code(), i == 0 ? crypto::errc::malformed : crypto::errc::authentication) << i;
    }
    // empty data and an empty purpose
    auto e = s.seal(slice<const byte>(), string());
    EXPECT_EQ(s.open(e, string())->size(), 0u);
    // too short, another version
    EXPECT_EQ(s.open(slice<const byte>(), string()).error().code(), crypto::errc::malformed);
    EXPECT_EQ(s.open(sealed.as_slice().subslice(0, 44), string("session")).error().code(), crypto::errc::malformed);
    // another set
    EXPECT_EQ(sealer::generate().open(sealed, string("session")).error().code(), crypto::errc::authentication);
}

TEST(Sealer, RotationAndRetirement) {
    auto a = of(Key1);
    auto old = a.seal(bytes(std::string("old")), string("p"));
    auto b = a.rotate();
    EXPECT_FALSE(a == b);
    EXPECT_TRUE(a == sealer(a));
    auto keys = b.keys();
    ASSERT_EQ(keys.size(), 2u);
    EXPECT_TRUE(keys[0].primary);
    EXPECT_FALSE(keys[1].primary);
    EXPECT_EQ(keys[1].id, a.keys()[0].id);
    // the old key opens, the new one seals
    EXPECT_TRUE(b.open(old, string("p")));
    auto fresh = b.seal(bytes(std::string("new")), string("p"));
    EXPECT_FALSE(a.open(fresh, string("p")));
    const uint32_t id_new = (uint32_t(uint8_t(fresh[1])) << 24) | (uint32_t(uint8_t(fresh[2])) << 16) | (uint32_t(uint8_t(fresh[3])) << 8) | uint8_t(fresh[4]);
    EXPECT_EQ(id_new, keys[0].id);
    // retired: refused as a wrong tag
    auto c = b.retire(keys[1].id);
    EXPECT_EQ(c.keys().size(), 1u);
    EXPECT_EQ(c.open(old, string("p")).error().code(), crypto::errc::authentication);
    EXPECT_TRUE(c.open(fresh, string("p")));
    EXPECT_THROW((void)b.retire(keys[0].id), std::invalid_argument);
    EXPECT_EQ(b.retire(12345).keys().size(), 2u);   // no such key: the same set
    // a known message with its id changed to one the set has not: refused
    auto unknown = fresh;
    unknown[1] ^= byte(0xff);
    EXPECT_EQ(b.open(unknown, string("p")).error().code(), crypto::errc::authentication);
    // from_keys: the primary and the previous, ids derived; duplicates and lengths refused
    vector<crypto::secret_bytes> prev;
    prev.push_back(crypto::secret_bytes(32));
    std::copy(Key1.begin(), Key1.end(), reinterpret_cast<uint8_t*>(prev[0].as_span().data()));
    auto d = sealer::from_keys(bytes(Key2), prev);
    ASSERT_TRUE(d);
    EXPECT_TRUE(d->open(old, string("p")));
    EXPECT_EQ(sealer::from_keys(bytes(Key1), prev).error().code(), crypto::errc::invalid_key);
    EXPECT_EQ(sealer::from_key(bytes(std::vector<uint8_t>(31))).error().code(), crypto::errc::invalid_key);
    vector<crypto::secret_bytes> shorter;
    shorter.push_back(crypto::secret_bytes(16));
    EXPECT_EQ(sealer::from_keys(bytes(Key2), shorter).error().code(), crypto::errc::invalid_key);
    // 1024 keys: the 1025th refused
    auto many = sealer::generate();
    for (int i = 1; i < 1024; ++i) {
        many = many.rotate();
    }
    EXPECT_EQ(many.keys().size(), 1024u);
    EXPECT_THROW((void)many.rotate(), std::length_error);
}

TEST(Sealer, TokensExpireByTheClock) {
    async::manual_clock clock;
    clock.install();
    auto s = sealer::generate();
    auto t = s.sign_token(string("u=1"), string("login"), std::chrono::seconds(10));
    auto st = s.seal_token(string("u=1"), string("login"), std::chrono::seconds(10));
    clock.advance(std::chrono::seconds(10));   // at the expiry: still valid
    EXPECT_TRUE(s.verify_token(t, string("login")));
    EXPECT_TRUE(s.open_token(st, string("login")));
    clock.advance(std::chrono::milliseconds(1));   // past it
    EXPECT_EQ(s.verify_token(t, string("login")).error().code(), crypto::errc::expired);
    EXPECT_EQ(s.open_token(st, string("login")).error().code(), crypto::errc::expired);
    // an expired token of another purpose is that first: the purpose before the clock
    EXPECT_EQ(s.verify_token(t, string("other")).error().code(), crypto::errc::verification);
    EXPECT_EQ(s.open_token(st, string("other")).error().code(), crypto::errc::authentication);
    clock.uninstall();
}

TEST(Sealer, TokenText) {
    auto s = sealer::generate();
    auto t = s.sign_token(string("payload"), string("p"), std::chrono::hours(1));
    auto st = s.seal_token(string("payload"), string("p"), std::chrono::hours(1));
    // another set's token: refused; tampering anywhere
    EXPECT_EQ(sealer::generate().verify_token(t, string("p")).error().code(), crypto::errc::verification);
    EXPECT_EQ(sealer::generate().open_token(st, string("p")).error().code(), crypto::errc::authentication);
    for (size_t i = 0; i < t.size(); ++i) {
        std::string bad = text(t);
        bad[i] = bad[i] == 'A' ? 'B' : 'A';
        auto r = s.verify_token(string(bad), string("p"));
        EXPECT_FALSE(r) << i;
    }
    // padding, a character outside base64url, the standard alphabet, too long: malformed before anything else
    EXPECT_EQ(s.verify_token(string(text(t) + "="), string("p")).error().code(), crypto::errc::malformed);
    EXPECT_EQ(s.verify_token(string(text(t) + "=="), string("p")).error().code(), crypto::errc::malformed);
    EXPECT_EQ(s.verify_token(string("a+b/"), string("p")).error().code(), crypto::errc::malformed);
    EXPECT_EQ(s.verify_token(string(""), string("p")).error().code(), crypto::errc::malformed);
    EXPECT_EQ(s.verify_token(string(std::string(64 * 1024 + 1, 'A')), string("p")).error().code(), crypto::errc::malformed);
    EXPECT_EQ(s.open_token(string(std::string(64 * 1024 + 1, 'A')), string("p")).error().code(), crypto::errc::malformed);
    // a payload whose token would pass 64 KiB: refused when made
    EXPECT_THROW((void)s.sign_token(string(std::string(48 * 1024, 'p')), string("p"), std::chrono::hours(1)), std::invalid_argument);
    EXPECT_THROW((void)s.seal_token(string(std::string(48 * 1024, 'p')), string("p"), std::chrono::hours(1)), std::invalid_argument);
    auto big = s.sign_token(string(std::string(40000, 'p')), string("p"), std::chrono::hours(1));
    EXPECT_LE(big.size(), 64u * 1024);
    EXPECT_TRUE(s.verify_token(big, string("p")));
    // a sealed token is not a signed one, nor the other way
    EXPECT_EQ(s.verify_token(st, string("p")).error().code(), crypto::errc::malformed);
    EXPECT_EQ(s.open_token(t, string("p")).error().code(), crypto::errc::malformed);
    // the payload readable in the signed token, not in the sealed one
    auto raw = encoding::base64::raw_url.decode(t);
    EXPECT_NE(std::string(reinterpret_cast<const char*>(raw->data()), raw->size()).find("payload"), std::string::npos);
    auto sraw = encoding::base64::raw_url.decode(st);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(sraw->data()), sraw->size()).find("payload"), std::string::npos);
}

TEST(Sealer, StreamsCutMovedAndRewrapped) {
    auto s = sealer::generate();
    const auto data = mixed(3 * 65536 + 7, 3);
    io::buffer out;
    ASSERT_TRUE(seal_stream(s, data, out, "b"));
    const auto sealed = vec(out.data());
    EXPECT_EQ(*open_stream(s, bytes(sealed), "b"), data);
    EXPECT_FALSE(open_stream(s, bytes(sealed), "c"));
    const size_t c = 65536 + 16, h = sealer::stream_header_size;
    // cut: at every chunk's end, without the last chunk, one byte short
    for (size_t cut : {h, h + c, h + 2 * c, h + 3 * c, sealed.size() - 1, h - 1, size_t(0)}) {
        auto r = open_stream(s, bytes(std::vector<uint8_t>(sealed.begin(), sealed.begin() + long(cut))), "b");
        EXPECT_FALSE(r) << cut;
    }
    // two chunks swapped
    auto swapped = sealed;
    std::swap_ranges(swapped.begin() + long(h), swapped.begin() + long(h + c), swapped.begin() + long(h + c));
    EXPECT_FALSE(open_stream(s, bytes(swapped), "b"));
    // data after the last chunk
    auto longer = sealed;
    longer.push_back(0);
    EXPECT_FALSE(open_stream(s, bytes(longer), "b"));
    // a stream of exactly two full chunks: the second is the last
    const auto two = mixed(2 * 65536, 5);
    io::buffer o2;
    ASSERT_TRUE(seal_stream(s, two, o2, "b"));
    EXPECT_EQ(vec(o2.data()).size(), h + 2 * c);
    EXPECT_EQ(*open_stream(s, o2.data(), "b"), two);
    auto first_only = vec(o2.data());
    first_only.resize(h + c);
    EXPECT_FALSE(open_stream(s, bytes(first_only), "b"));   // the first full chunk is not a last one
    // rewrap: the header under a new primary, the data untouched; the old key retired
    auto t = s.rotate();
    auto header = t.rewrap(bytes(sealed));
    ASSERT_TRUE(header);
    ASSERT_EQ(header->size(), h);
    auto moved = sealed;
    std::copy(reinterpret_cast<const uint8_t*>(header->data()), reinterpret_cast<const uint8_t*>(header->data()) + h, moved.begin());
    auto u = t.retire(s.keys()[0].id);
    EXPECT_EQ(*open_stream(u, bytes(moved), "b"), data);
    EXPECT_FALSE(open_stream(u, bytes(sealed), "b"));
    EXPECT_EQ(u.rewrap(bytes(sealed)).error().code(), crypto::errc::authentication);
    EXPECT_EQ(u.rewrap(bytes(std::vector<uint8_t>(h - 1))).error().code(), crypto::errc::malformed);
    // 10 MiB of mixed entropy, through
    const auto big = mixed(10 << 20, 11);
    io::buffer ob;
    ASSERT_TRUE(seal_stream(s, big, ob, "big"));
    EXPECT_EQ(*open_stream(s, ob.data(), "big"), big);
}

TEST(Sealer, ExportImportAndTheKeyring) {
    auto s = of(Key1).rotate();
    const auto wk = unhex(std::string(64, '3'));
    auto text_of = s.export_keys(bytes(wk));
    auto back = sealer::import_keys(text_of, bytes(wk));
    ASSERT_TRUE(back) << back.error().message().as_string_view();
    ASSERT_EQ(back->keys().size(), 2u);
    EXPECT_EQ(back->keys()[0].id, s.keys()[0].id);
    EXPECT_TRUE(back->keys()[0].primary);
    EXPECT_EQ(back->keys()[1].id, s.keys()[1].id);
    EXPECT_EQ(back->keys()[0].created.unix_milli(), s.keys()[0].created.unix_milli());
    auto msg = s.seal(bytes(std::string("x")), string("p"));
    EXPECT_TRUE(back->open(msg, string("p")));
    // a wrong wrapping key, a changed text, the limits
    EXPECT_EQ(sealer::import_keys(text_of, bytes(unhex(std::string(64, '4')))).error().code(), crypto::errc::authentication);
    EXPECT_EQ(sealer::import_keys(string("{}"), bytes(wk)).error().code(), crypto::errc::malformed);
    EXPECT_EQ(sealer::import_keys(string("not json"), bytes(wk)).error().code(), crypto::errc::malformed);
    EXPECT_EQ(sealer::import_keys(string(std::string(1024 * 1024 + 1, ' ')), bytes(wk)).error().code(), crypto::errc::malformed);
    EXPECT_EQ(sealer::import_keys(text_of, bytes(std::vector<uint8_t>(31))).error().code(), crypto::errc::invalid_key);
    EXPECT_THROW((void)s.export_keys(bytes(std::vector<uint8_t>(31))), std::invalid_argument);
    std::string swapped = text(text_of);
    const auto id0 = std::to_string(s.keys()[0].id), id1 = std::to_string(s.keys()[1].id);
    // a sealed key moved under another id: refused (the id is the sealing's additional data)
    auto first = swapped.find("\"id\":" + id1);
    swapped.replace(first, 5 + id1.size(), "\"id\":" + id0);
    EXPECT_FALSE(sealer::import_keys(string(swapped), bytes(wk)));
    // 1025 keys: refused before any is opened
    std::string many = "{\"v\":1,\"primary\":1,\"keys\":[";
    for (int i = 0; i < 1025; ++i) {
        many += std::string(i ? "," : "") + "{\"id\":1,\"created\":0,\"sealed\":\"AA\"}";
    }
    many += "]}";
    EXPECT_EQ(sealer::import_keys(string(many), bytes(wk)).error().code(), crypto::errc::malformed);
    // the keyring: made when absent, read back the same, removed
    const std::string service = "org.sgcl.test.sealer." + std::to_string(getpid());
    auto k1 = sealer::from_keyring(string(service), string("app"));
    if (!k1 && k1.error().code() == crypto::errc::unavailable) {
        GTEST_SKIP() << "no keyring";
    }
    ASSERT_TRUE(k1) << k1.error().message().as_string_view();
    auto k2 = sealer::from_keyring(string(service), string("app"));
    ASSERT_TRUE(k2);
    EXPECT_EQ(k2->keys()[0].id, k1->keys()[0].id);
    auto rotated = k1->rotate();
    ASSERT_TRUE(rotated.to_keyring(string(service), string("app")));
    auto k3 = sealer::from_keyring(string(service), string("app"));
    ASSERT_TRUE(k3);
    EXPECT_EQ(k3->keys().size(), 2u);
    EXPECT_TRUE(k3->open(k1->seal(bytes(std::string("z")), string("p")), string("p")));
    EXPECT_TRUE(crypto::keyring::remove(string(service), string("app")));
}

TEST(Sealer, KeysNeverInManagedMemory) {
    // the raw keys and the keys derived from them: never in a managed page
    // (random keys: a run of 00 01 02 … is in managed memory for other reasons)
    std::mt19937 g(4242);
    std::vector<uint8_t> k1(32), k2(32);
    for (auto& b : k1) {
        b = uint8_t(g());
    }
    for (auto& b : k2) {
        b = uint8_t(g());
    }
    std::vector<managed_scan::bytes_t> patterns;
    patterns.emplace_back(k1.begin(), k1.begin() + 24);
    patterns.emplace_back(k2.begin(), k2.begin() + 24);
    const size_t found = managed_scan::found_after(patterns, [&] {
        auto s = of(k1);
        crypto::secret_bytes prev[1] = {crypto::secret_bytes(32)};   // on the stack: from_keys takes a view
        std::copy(k2.begin(), k2.end(), reinterpret_cast<uint8_t*>(prev[0].as_span().data()));
        auto t = *sealer::from_keys(bytes(k1), prev);
        auto r = t.rotate().retire(t.keys()[1].id);
        auto m = r.seal(bytes(std::string("data")), string("p"));
        (void)r.open(m, string("p"));
        (void)r.sign_token(string("x"), string("p"), std::chrono::minutes(1));
        auto wk = unhex(std::string(64, '9'));
        auto e = sealer::import_keys(t.export_keys(bytes(wk)), bytes(wk));
        (void)e;
        io::buffer out;
        (void)seal_stream(r, std::vector<uint8_t>(100, 1), out, "p");
    });
    EXPECT_EQ(found, 0u);
}

// from_keys takes the earlier keys as a view of the caller's secret_bytes
// (an array or std::array on the stack, a std::vector), never asking for a
// managed container their inline bytes would lie in; a set made from them
// opens what those keys sealed, and refuses the lengths and duplicates
TEST(Sealer, FromKeysTakesAViewOfSecrets) {
    crypto::secret_bytes prev[2] = {crypto::secret_bytes(32), crypto::secret_bytes(32)};
    std::copy(Key1.begin(), Key1.end(), reinterpret_cast<uint8_t*>(prev[0].as_span().data()));
    for (size_t i = 0; i < 32; ++i) {
        prev[1].as_span()[i] = byte(0x40 + i);
    }
    const auto old1 = of(Key1).seal(bytes(std::string("one")), string("p"));
    // generic: on a from_keys that takes no view the call is not made and the flag stays false
    const bool takes_array = [&](auto& keys) {
        using Secret = std::remove_cvref_t<decltype(keys[0])>;   // dependent: checked only when the call is made
        if constexpr (requires { sealer::from_keys(bytes(Key2), keys); }) {
            auto s = sealer::from_keys(bytes(Key2), keys);
            EXPECT_TRUE(s);
            if (s) {
                EXPECT_EQ(s->keys().size(), 3u);
                auto o = s->open(old1, string("p"));
                EXPECT_TRUE(o);
                if (o) {
                    EXPECT_EQ(std::string(reinterpret_cast<const char*>(o->data()), o->size()), "one");
                }
            }
            std::array<Secret, 1> other = {Secret(32)};
            std::copy(Key2.begin(), Key2.end(), reinterpret_cast<uint8_t*>(other[0].as_span().data()));
            EXPECT_EQ(sealer::from_keys(bytes(Key2), other).error().code(), crypto::errc::invalid_key);   // one id twice
            std::vector<Secret> shorter;
            shorter.push_back(Secret(31));
            EXPECT_EQ(sealer::from_keys(bytes(Key2), shorter).error().code(), crypto::errc::invalid_key);
            EXPECT_EQ(sealer::from_keys(bytes(Key2), span<const Secret>())->keys().size(), 1u);
            return true;
        } else {
            return false;
        }
    }(prev);
    EXPECT_TRUE(takes_array);
}

// A stream of any size takes the memory of one chunk: the peak of sealing
// and of opening 1 MiB and 16 MiB (the input already in a buffer, the
// output discarded) within a few KiB of each other and under 256 KiB
TEST(Sealer, StreamMemoryIsOneChunk) {
    auto s = sealer::generate();
    size_t peak_seal[2], peak_open[2];
    for (int i = 0; i < 2; ++i) {
        const auto data = mixed(i ? 16 << 20 : 1 << 20, 9);
        io::buffer in(bytes(data)), in2(bytes(data)), sealed;
        ASSERT_TRUE(s.seal_stream(in, sealed, string("m")));
        {
            memory_meter m;
            ASSERT_TRUE(s.seal_stream(in2, io::discard, string("m")));
            m.stop();
            peak_seal[i] = m.peak_bytes();
        }
        io::buffer again(sealed.data());
        memory_meter m;
        ASSERT_TRUE(s.open_stream(again, io::discard, string("m")));
        m.stop();
        peak_open[i] = m.peak_bytes();
    }
    EXPECT_LT(peak_open[1], 256u * 1024) << peak_open[0];
    EXPECT_LT(peak_open[1], peak_open[0] + 4096) << peak_open[0];
    EXPECT_LT(peak_seal[1], 256u * 1024) << peak_seal[0];
    EXPECT_LT(peak_seal[1], peak_seal[0] + 4096) << peak_seal[0];
}

namespace {
    // A writer that keeps the size of each write
    struct WriteSizes {
    public:
        using families = sgcl::families<io::family::writer>;

        std::vector<size_t> sizes;

        expected<size_t, io::error> write(span<const byte> d) {
            sizes.push_back(d.size());
            return d.size();
        }
    };

    // A writer that takes `limit` bytes and then fails for good: the write
    // that would pass the limit keeps the bytes up to it and returns an
    // error that counts them (op "cut out"); every write after it is
    // counted and fails
    struct CutOut {
    public:
        using families = sgcl::families<io::family::writer>;

        explicit CutOut(size_t limit) noexcept
        : limit(limit) {
        }

        size_t limit;
        bool failed = false;
        size_t writes_after = 0;
        std::vector<uint8_t> taken;   // plain: a test's

        expected<size_t, io::error> write(span<const byte> d) {
            if (failed) {
                ++writes_after;
                return unexpected(io::error(std::make_error_code(std::errc::broken_pipe), string("cut out")));
            }
            const size_t k = std::min(d.size(), limit - taken.size());
            taken.insert(taken.end(), reinterpret_cast<const uint8_t*>(d.data()), reinterpret_cast<const uint8_t*>(d.data()) + k);
            if (k < d.size()) {
                failed = true;
                return unexpected(io::error(std::make_error_code(std::errc::broken_pipe), string("cut out"), string(), k));
            }
            return d.size();
        }
    };
}

// seal_stream over an out that fails after its first bytes, cut at the end
// of every write (the header, each chunk), a byte before and after it and
// inside each: the call returns out's error, the first one, and writes
// nothing after it; what lies in out does not open as a stream, here
// (open_stream: "whole only when the call succeeds") nor by the oracle
// (tests/crypto/sealer_oracle.py open-stream): the last chunk, which only a
// whole stream has, is what a cut one lacks
TEST(Sealer, AStreamWhoseOutFailsLeavesNoStream) {
    const sealer s = of(Key1);
    const auto data = mixed(2 * 65536 + 1000, 1597);
    sgcl::tracked_ptr<WriteSizes> sizes = make_tracked<WriteSizes>();
    {
        io::buffer in(bytes(data));
        ASSERT_TRUE(s.seal_stream(in, io::writer(sizes), "backup"));
    }
    std::vector<size_t> cuts = {0, 1};
    size_t total = 0;
    for (size_t n : sizes->sizes) {
        for (size_t c : {total + n / 2, total + n - 1, total + n, total + n + 1}) {
            cuts.push_back(c);
        }
        total += n;
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    ASSERT_EQ(total, sealer::stream_header_size + data.size() + 3 * 16);
#if !defined(_WIN32)
    sgcl_test::TempDir dir("sealer_cut");
    const bool python = have_python();
#endif
    size_t tried = 0, oracle_runs = 0, dropped = 0;
    for (size_t c : cuts) {
        if (c >= total) {
            continue;
        }
        sgcl::tracked_ptr<CutOut> out = make_tracked<CutOut>(c);
        io::buffer in(bytes(data));
        auto r = s.seal_stream(in, io::writer(out), "backup");
        ASSERT_FALSE(r) << c;
        EXPECT_EQ(r.error().code(), std::make_error_code(std::errc::broken_pipe)) << c;
        EXPECT_EQ(text(r.error().op()), "cut out") << c << ": not out's error";
        EXPECT_EQ(out->writes_after, 0u) << c << ": written after the first error";
        ASSERT_EQ(out->taken.size(), c);
        ++tried;
        EXPECT_FALSE(open_stream(s, bytes(out->taken), "backup")) << c;
#if !defined(_WIN32)
        if (python) {
            const auto cut = dir.path() / "cut.bin", plain = dir.path() / "plain.bin";
            std::ofstream(cut, std::ios::binary).write(reinterpret_cast<const char*>(out->taken.data()), std::streamsize(c));
            auto o = sgcl_test::run_capped("python3 -I '" + (source_root() / "tests/crypto/sealer_oracle.py").string() + "' open-stream " +
                                               hex(bytes(Key1)) + " " + hex_of("backup") + " '" + cut.string() + "' '" + plain.string() + "'",
                                           120);
            ++oracle_runs;
            if (o.capped) {
                ++dropped;
                continue;
            }
            // "fail", or a refusal by the oracle's own exception (a chunk too short for its tag)
            EXPECT_TRUE(o.out == "fail\n" || (o.status != 0 && o.out.empty())) << c << ": the oracle opened a cut stream: " << o.out;
        }
#endif
    }
    std::printf("[ cut seal_stream ] %zu cuts, %zu opened by the oracle, %zu dropped queries\n", tried, oracle_runs, dropped);
    EXPECT_EQ(dropped, 0u) << "the oracle past its cap of 120 s";
}
