//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp's USM (src/net/snmp/detail/message.h): RFC 3414 A.3.2's SHA
// key and its localization; RFC 7860's SHA-2 keys and truncated MACs
// against python3's hashlib and hmac; AES-CFB-128 against openssl enc; the
// AES-192/256 key extensions of draft-blumenthal-aes-usm and
// draft-reeder-snmpv3-usm-3desede against python3 written from the
// drafts; a v3 message's MAC checked and a byte changed refused; the
// encrypted scoped PDU decrypted; the password rules (no password of fewer
// than 8 characters: the empty one never divides).
#include <tests/types.h>
#include <tests/net/bind_named.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/net/snmp.h>
#include <src/net/snmp/detail/client.h>
#include <src/net/snmp/detail/message.h>
#include <src/net/snmp/detail/notification.h>
#include <tests/crypto/stack_search.h>

#include <time.h>

#include <cstring>
#include <new>
#include <set>
#include <string>
#include <vector>

namespace {
    namespace snmp = sgcl::net::snmp;
    namespace sd = sgcl::net::snmp::detail;
    using Bytes = std::vector<uint8_t>;

    std::string hex(const Bytes& b) {
        static const char* d = "0123456789abcdef";
        std::string s;
        for (uint8_t c : b) {
            s += d[c >> 4];
            s += d[c & 15];
        }
        return s;
    }

    // A key (crypto::secret_bytes, DESIGN 773) as hex, for the comparisons with the oracles
    std::string hex(const sgcl::crypto::secret_bytes& b) {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(b.as_span().data());
        return hex(Bytes(p, p + b.size()));
    }

    Bytes unhex(const std::string& s) {
        Bytes b;
        for (size_t i = 0; i + 1 < s.size(); i += 2) {
            b.push_back(uint8_t(std::stoi(s.substr(i, 2), nullptr, 16)));
        }
        return b;
    }

    std::string trim(std::string s) {
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) {
            s.pop_back();
        }
        return s;
    }

    const char* hash_name(snmp::auth a) {
        switch (a) {
            case snmp::auth::sha224: return "sha224";
            case snmp::auth::sha256: return "sha256";
            case snmp::auth::sha384: return "sha384";
            case snmp::auth::sha512: return "sha512";
            default: return "sha1";
        }
    }

    // python3 -I: RFC 3414 A.2's password to key and its localization, written apart
    std::string python_key(snmp::auth a, const std::string& password, const Bytes& engine) {
        const std::string script = "import hashlib,sys\n"
                                   "h=hashlib.new(sys.argv[1]);p=sys.argv[2].encode();e=bytes.fromhex(sys.argv[3])\n"
                                   "buf=(p*(1048576//len(p)+1))[:1048576];h.update(buf);ku=h.digest()\n"
                                   "print(hashlib.new(sys.argv[1],ku+e+ku).hexdigest())\n";
        return trim(bind_test::run("python3 -I -c '" + script + "' " + hash_name(a) + " '" + password + "' " + hex(engine)));
    }
}

// RFC 3414 A.3.2: "maplesyrup", SHA, engine 00..02
TEST(SnmpUsm, Rfc3414ShaVector) {
    crypto::secret_bytes ku;
    ASSERT_TRUE(sd::usm_password_key(snmp::auth::sha1, "maplesyrup", ku));
    EXPECT_EQ(hex(ku), "9fb5cc0381497b3793528939ff788d5d79145211");
    const Bytes engine = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};
    EXPECT_EQ(hex(sd::usm_localize(snmp::auth::sha1, ku, engine.data(), engine.size())), "6695febc9288e36282235fc7151f128497b38f3f");
}

// RFC 7860's hashes (and SHA-1) against python3, a password not dividing a megabyte
TEST(SnmpUsm, Rfc7860KeysAgainstPython) {
    if (!bind_test::have("python3")) {
        GTEST_SKIP() << "python3 not found";
    }
    const Bytes engine = {0x80, 0x00, 0x1f, 0x88, 0x80, 0x5a, 0x2c, 0x1d, 0x9e, 0x01, 0x02, 0x03};
    for (snmp::auth a : {snmp::auth::sha1, snmp::auth::sha224, snmp::auth::sha256, snmp::auth::sha384, snmp::auth::sha512}) {
        crypto::secret_bytes ku;
        ASSERT_TRUE(sd::usm_password_key(a, "seven-x", ku) == false);   // 7 characters
        ASSERT_TRUE(sd::usm_password_key(a, "passw0rd-of-odd-length", ku));
        EXPECT_EQ(ku.size(), sd::usm_hash_size(a));
        EXPECT_EQ(hex(sd::usm_localize(a, ku, engine.data(), engine.size())), python_key(a, "passw0rd-of-odd-length", engine)) << hash_name(a);
    }
    EXPECT_EQ(sd::usm_mac_size(snmp::auth::sha1), 12u);
    EXPECT_EQ(sd::usm_mac_size(snmp::auth::sha224), 16u);
    EXPECT_EQ(sd::usm_mac_size(snmp::auth::sha256), 24u);
    EXPECT_EQ(sd::usm_mac_size(snmp::auth::sha384), 32u);
    EXPECT_EQ(sd::usm_mac_size(snmp::auth::sha512), 48u);
    EXPECT_EQ(sd::usm_mac_size(snmp::auth::none), 0u);
}

// No password of fewer than 8 characters; the empty one refused before any division by its length
TEST(SnmpUsm, ShortPasswordsRefused) {
    crypto::secret_bytes ku;
    EXPECT_FALSE(sd::usm_password_key(snmp::auth::sha256, "", ku));
    EXPECT_FALSE(sd::usm_password_key(snmp::auth::sha256, "1234567", ku));
    EXPECT_TRUE(sd::usm_password_key(snmp::auth::sha256, "12345678", ku));
    snmp::options o;
    o.user = snmp::user{.name = "u", .auth = snmp::auth::sha1, .auth_password = ""};
    o.timeout = 100 * millisecond;
    o.retries = 0;
    auto c = snmp::client::connect("127.0.0.1:9", o);
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), snmp::errc::weak_password);
    o.user = snmp::user{.name = "u", .privacy = snmp::privacy::aes128, .privacy_password = "longenough"};
    c = snmp::client::connect("127.0.0.1:9", o);
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), std::errc::invalid_argument);   // privacy without authentication
}

// AES-CFB-128 (RFC 3826 §3.1.3) against openssl enc, a length not a multiple of 16
TEST(SnmpUsm, AesCfbAgainstOpenssl) {
    if (!bind_test::have("openssl")) {
        GTEST_SKIP() << "openssl not found";
    }
    for (size_t key_size : {size_t(16), size_t(24), size_t(32)}) {
        Bytes key(key_size), iv(16), data(77);
        for (size_t i = 0; i < key.size(); ++i) {
            key[i] = uint8_t(i * 7 + 1);
        }
        for (size_t i = 0; i < 16; ++i) {
            iv[i] = uint8_t(0xA0 + i);
        }
        for (size_t i = 0; i < data.size(); ++i) {
            data[i] = uint8_t(i * 13);
        }
        Bytes enc = data;
        crypto::secret_bytes key_secret(key_size);   // the cipher's key as the module holds it
        sgcl::detail::copy_bytes(key_secret.as_span().data(), key.data(), key.size());
        sd::usm_aes_cfb(key_secret, iv.data(), enc.data(), enc.size(), true);
        const std::string cipher = "aes-" + std::to_string(key_size * 8) + "-cfb";
        const std::string out = trim(bind_test::run("printf '%s' " + hex(data) + " | xxd -r -p | openssl enc -" + cipher + " -K " + hex(key) + " -iv " + hex(iv) +
                                                    " -nopad | xxd -p | tr -d '\\n'"));
        EXPECT_EQ(hex(enc), out) << cipher;
        sd::usm_aes_cfb(key_secret, iv.data(), enc.data(), enc.size(), false);
        EXPECT_EQ(enc, data);
    }
}

// The AES-192/256 key extensions: Blumenthal (Kul || H(Kul) ...) and Reeder (Kul || localize(password_to_key(Kul))),
// against python3 written from the drafts
TEST(SnmpUsm, KeyExtensionsAgainstPython) {
    if (!bind_test::have("python3")) {
        GTEST_SKIP() << "python3 not found";
    }
    const Bytes engine = {0x80, 0, 0, 0, 5, 1, 2, 3, 4, 5, 6, 7, 8};
    crypto::secret_bytes ku;
    ASSERT_TRUE(sd::usm_password_key(snmp::auth::sha1, "privacy-password", ku));
    const std::string script = "import hashlib,sys\n"
                               "def ku(p):\n"
                               "  return hashlib.sha1((p*(1048576//len(p)+1))[:1048576]).digest()\n"
                               "def loc(k,e):\n"
                               "  return hashlib.sha1(k+e+k).digest()\n"
                               "e=bytes.fromhex(sys.argv[1]);n=int(sys.argv[2]);kul=loc(ku(\"privacy-password\".encode()),e)\n"
                               "b=kul\n"
                               "while len(b)<n: b+=hashlib.sha1(b).digest()\n"
                               "r=kul\n"
                               "while len(r)<n: r+=loc(ku(r),e)\n"
                               "print(b[:n].hex(),r[:n].hex())\n";
    for (size_t n : {size_t(24), size_t(32)}) {
        const std::string out = trim(bind_test::run("python3 -I -c '" + std::string(script) + "' " + hex(engine) + " " + std::to_string(n)));
        const size_t space = out.find(' ');
        ASSERT_NE(space, std::string::npos) << out;
        const snmp::privacy blumenthal = n == 24 ? snmp::privacy::aes192 : snmp::privacy::aes256;
        const snmp::privacy reeder = n == 24 ? snmp::privacy::aes192_cisco : snmp::privacy::aes256_cisco;
        EXPECT_EQ(hex(sd::usm_priv_key(snmp::auth::sha1, blumenthal, ku, engine.data(), engine.size())), out.substr(0, space));
        EXPECT_EQ(hex(sd::usm_priv_key(snmp::auth::sha1, reeder, ku, engine.data(), engine.size())), out.substr(space + 1));
    }
    // AES-128: the localized key's first 16 bytes
    const crypto::secret_bytes kul = sd::usm_localize(snmp::auth::sha1, ku, engine.data(), engine.size());
    EXPECT_EQ(hex(sd::usm_priv_key(snmp::auth::sha1, snmp::privacy::aes128, ku, engine.data(), engine.size())), hex(kul).substr(0, 32));
}

// A v3 message: written, its header read, its MAC verified (any byte changed: refused), its scoped PDU
// decrypted; the MAC against python3's hmac over the message with the MAC zeroed
TEST(SnmpUsm, MessageAuthenticatedAndEncrypted) {
    const Bytes engine = {0x80, 0, 0, 0, 5, 9, 9, 9, 9, 9, 9, 9, 9};
    for (snmp::auth a : {snmp::auth::sha1, snmp::auth::sha256, snmp::auth::sha512}) {
        sd::UsmKeys keys;
        keys.auth = a;
        keys.privacy = snmp::privacy::aes128;
        crypto::secret_bytes ku, pku;
        ASSERT_TRUE(sd::usm_password_key(a, "authentication", ku));
        ASSERT_TRUE(sd::usm_password_key(a, "privacy-pass", pku));
        keys.auth_key = sd::usm_localize(a, ku, engine.data(), engine.size());
        keys.priv_key = sd::usm_priv_key(a, keys.privacy, pku, engine.data(), engine.size());
        sd::SnmpV3 m;
        m.msg_id = 4242;
        m.flags = sd::SnmpFlagAuth | sd::SnmpFlagPriv | sd::SnmpFlagReportable;
        m.engine_id = engine;
        m.boots = 3;
        m.time = 1234;
        m.user = "operator";
        m.context_engine = engine;
        m.pdu.type = sd::ber::get;
        m.pdu.request_id = 77;
        m.pdu.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.2.1.1.5.0"), snmp::value()});
        const Bytes wire = sd::v3_encode(m, &keys, 0x0102030405060708ull);
        sd::SnmpV3Head h;
        ASSERT_TRUE(sd::v3_parse(wire.data(), wire.size(), h));
        EXPECT_EQ(h.msg_id, 4242);
        EXPECT_EQ(h.user, "operator");
        EXPECT_EQ(h.engine_id, engine);
        EXPECT_EQ(h.boots, 3u);
        EXPECT_EQ(h.time, 1234u);
        EXPECT_TRUE(h.encrypted);
        EXPECT_EQ(h.priv, (Bytes{1, 2, 3, 4, 5, 6, 7, 8}));
        EXPECT_EQ(h.auth_n, sd::usm_mac_size(a));
        EXPECT_TRUE(sd::v3_authentic(wire.data(), wire.size(), h, keys));
        sd::SnmpV3 back;
        ASSERT_TRUE(sd::v3_scoped(h, &keys, back));
        EXPECT_EQ(back.pdu.request_id, 77);
        ASSERT_EQ(back.pdu.bindings.size(), 1u);
        EXPECT_EQ(back.pdu.bindings[0].name, snmp::oid("1.3.6.1.2.1.1.5.0"));
        // without the privacy key: no PDU
        EXPECT_FALSE(sd::v3_scoped(h, nullptr, back));
        // every byte flipped in turn: the MAC refuses it (or it no longer reads)
        for (size_t i = 0; i < wire.size(); ++i) {
            Bytes x = wire;
            x[i] ^= 0x01;
            sd::SnmpV3Head hx;
            if (sd::v3_parse(x.data(), x.size(), hx)) {
                EXPECT_FALSE(sd::v3_authentic(x.data(), x.size(), hx, keys)) << i;
            }
        }
        if (bind_test::have("python3")) {
            Bytes zeroed = wire;
            for (size_t i = 0; i < h.auth_n; ++i) {
                zeroed[h.auth_at + i] = 0;
            }
            const std::string py = trim(bind_test::run("python3 -I -c 'import hmac,hashlib,sys;print(hmac.new(bytes.fromhex(sys.argv[1]),bytes.fromhex(sys.argv[2]),sys.argv[3]).hexdigest()[:2*int(sys.argv[4])])' " +
                                                       hex(keys.auth_key) + " " + hex(zeroed) + " " + hash_name(a) + " " + std::to_string(h.auth_n)));
            EXPECT_EQ(hex(Bytes(wire.begin() + long(h.auth_at), wire.begin() + long(h.auth_at + h.auth_n))), py) << hash_name(a);
        }
    }
    // privacy without authentication in a header: not a message (RFC 3412 §7.2 5)
    sd::SnmpV3 m;
    m.flags = sd::SnmpFlagReportable;
    m.engine_id = engine;
    Bytes wire = sd::v3_encode(m, nullptr, 0);
    sd::SnmpV3Head h;
    ASSERT_TRUE(sd::v3_parse(wire.data(), wire.size(), h));
    // msgFlags is the one-byte OCTET STRING after msgMaxSize: find 04 01 04 and make it 04 01 06
    for (size_t i = 0; i + 2 < wire.size(); ++i) {
        if (wire[i] == 0x04 && wire[i + 1] == 0x01 && wire[i + 2] == 0x04) {
            wire[i + 2] = 0x06;
            break;
        }
    }
    EXPECT_FALSE(sd::v3_parse(wire.data(), wire.size(), h));
}

// A spoofed authPriv trap (an engine id the receiver has not seen, a MAC made
// with another password) costs the receiver its authentication key alone:
// the privacy key, whose Reeder extension (aes192_cisco, aes256_cisco) hashes
// a megabyte per key, is made only for a trap that authenticated (review
// c1-g18-b C7: 1.3 ms per spoofed datagram before, 2000 times an aes128
// one's). The work of 100 such traps, counted in this thread's CPU time, is
// less than that of one password-to-key hash measured in the same run (each
// trap before: one of those and more)
TEST(SnmpUsm, SpoofedTrapDerivesNoPrivacyKey) {
    auto cpu_ns = [] {
        timespec t;
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
    };
    for (snmp::privacy p : {snmp::privacy::aes256_cisco, snmp::privacy::aes192_cisco}) {
        tracked_ptr<sd::SnmpReceiverState> st = make_tracked<sd::SnmpReceiverState>(16);
        st->engine_id = {0x80, 0, 0, 0, 5, 3, 3, 3, 3, 3, 3, 3, 3};
        sd::SnmpClientState keys;
        ASSERT_FALSE(sd::snmp_user_keys(keys, snmp::user{.name = "cisco", .auth = snmp::auth::sha1, .auth_password = "authpass123", .privacy = p, .privacy_password = "privpass123"},
                                        "test"));
        sd::SnmpReceiverUser u;
        u.name = "cisco";
        u.auth = snmp::auth::sha1;
        u.privacy = p;
        u.auth_ku = keys.auth_ku.clone();
        u.priv_ku = keys.priv_ku.clone();
        st->users.push_back(std::move(u));
        // the forger's trap: authPriv, its own engine id, keys of a password it guessed wrong
        const Bytes engine = {0x80, 0, 0, 0, 5, 6, 6, 6, 6, 6, 6, 6, 6};
        crypto::secret_bytes ku;
        ASSERT_TRUE(sd::usm_password_key(snmp::auth::sha1, "not-the-password", ku));
        sd::UsmKeys forged;
        forged.auth = snmp::auth::sha1;
        forged.privacy = p;
        forged.auth_key = sd::usm_localize(snmp::auth::sha1, ku, engine.data(), engine.size());
        forged.priv_key = sd::usm_priv_key(snmp::auth::sha1, p, ku, engine.data(), engine.size());
        sd::SnmpV3 m;
        m.msg_id = 1;
        m.flags = sd::SnmpFlagAuth | sd::SnmpFlagPriv;
        m.engine_id = engine;
        m.boots = 1;
        m.time = 10;
        m.user = "cisco";
        m.context_engine = engine;
        m.pdu.type = sd::ber::trap;
        m.pdu.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.2.1.1.3.0"), snmp::value::timeticks(1)});
        m.pdu.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.6.3.1.1.4.1.0"), snmp::value::object_id(snmp::oid("1.3.6.1.4.1.1.0.1"))});
        const Bytes wire = sd::v3_encode(m, &forged, 7);
        crypto::secret_bytes k;
        const int64_t k0 = cpu_ns();
        ASSERT_TRUE(sd::usm_password_key(snmp::auth::sha1, "privpass123", k));
        const int64_t one_key = cpu_ns() - k0;
        const int64_t t0 = cpu_ns();
        for (int i = 0; i < 100; ++i) {
            snmp::notification n;
            Bytes reply;
            EXPECT_FALSE(sd::snmp_receive(*st, wire.data(), wire.size(), {}, n, reply));
        }
        const int64_t traps = cpu_ns() - t0;
        EXPECT_LT(traps, one_key) << "100 spoofed traps " << traps << " ns, one password key " << one_key << " ns";
        EXPECT_EQ(st->dropped.load(), 100u);
        EXPECT_TRUE(st->senders.empty());   // nothing kept of a trap that did not authenticate
    }
}

#if defined(SGCL_TEST_STACK_WORDS)
namespace {
    using Words = std::set<uint64_t>;

    // Every 8-byte window of s, at each of its offsets: a buffer may hold s at any alignment
    void add_windows(Words& w, const uint8_t* s, size_t n) {
        for (size_t i = 0; i + 8 <= n; ++i) {
            uint64_t v;
            std::memcpy(&v, s + i, 8);
            w.insert(v);
        }
    }

    // s as a hasher's chaining words lie in memory: each word of `word` bytes reversed (the digest is big-endian)
    std::vector<uint8_t> as_words(const uint8_t* s, size_t n, size_t word) {
        std::vector<uint8_t> out(s, s + n);
        for (size_t i = 0; i + word <= n; i += word) {
            for (size_t j = 0; j < word / 2; ++j) {
                std::swap(out[i + j], out[i + word - 1 - j]);
            }
        }
        return out;
    }

    // The chaining words of the hash after RFC 3414 A.2's megabyte, before the padding block makes them Ku: the
    // state a hasher left unzeroed keeps (white-box: MdStream's words stand first in the hasher, md.h). The
    // hasher is built in zeroed storage, so its buffer holds nothing of the test's stack
    template<class H>
    std::vector<uint8_t> chaining_state(const std::string& password) {
        alignas(H) unsigned char raw[sizeof(H)] = {};
        H* h = ::new (raw) H;
        std::string mega;
        mega.reserve(1048576 + password.size());
        while (mega.size() < 1048576) {
            mega += password;
        }
        mega.resize(1048576);
        h->update(sgcl::span<const sgcl::byte>(reinterpret_cast<const sgcl::byte*>(mega.data()), mega.size()));
        std::vector<uint8_t> state(raw, raw + H::digest_size);   // SHA-1, SHA-256, SHA-512: the words are the digest's size
        sgcl::crypto::detail::secure_zero(raw, sizeof raw);
        return state;
    }
}

// RULES 3.17: after usm_password_key nothing of the password (its bytes, at any offset, in a block's buffer) nor of
// Ku (its bytes, its words, the chaining state that gives it) is on the stack below the caller; after usm_localize
// nothing of Ku (H(Ku || engineID || Ku) is under one block: it lay whole in the hasher's buffer). The base left the
// hasher and value()'s finished copy unzeroed: the password 9 times (SHA-512's 128-byte buffer), Ku up to 3 times
// after the localization (the reviewer's probe, rv-secret-text-net-e/probe/residue2.cpp)
TEST(SnmpUsm, KeyDerivationLeavesNoPasswordOrKeyOnTheStack) {
    const std::string password = "Pr0be-pass-Q7";   // 13 bytes: no word of it repeats within a 64-byte block
    const uint8_t engine[5] = {0x80, 0, 0, 0, 1};
    struct Kind {
        snmp::auth a;
        const char* name;
        size_t word;
        std::vector<uint8_t> state;
    };
    const Kind kinds[] = {{snmp::auth::sha1, "sha1", 4, chaining_state<sgcl::crypto::sha1>(password)},
                          {snmp::auth::sha256, "sha256", 4, chaining_state<sgcl::crypto::sha256>(password)},
                          {snmp::auth::sha512, "sha512", 8, chaining_state<sgcl::crypto::sha512>(password)}};
    for (const Kind& k : kinds) {
        crypto::secret_bytes ku;
        ASSERT_TRUE(sd::usm_password_key(k.a, password, ku));
        const auto* kp = reinterpret_cast<const uint8_t*>(ku.as_span().data());
        Words pw, key;
        std::string stream;
        while (stream.size() < 2 * password.size() + 8) {
            stream += password;
        }
        add_windows(pw, reinterpret_cast<const uint8_t*>(stream.data()), stream.size());
        add_windows(key, kp, ku.size());
        const std::vector<uint8_t> kw = as_words(kp, ku.size(), k.word);
        add_windows(key, kw.data(), kw.size());
        add_windows(key, k.state.data(), k.state.size());
        Words both = pw;
        both.insert(key.begin(), key.end());
        const size_t after_key = stack_search::left_by(both, [&] {
            crypto::secret_bytes out;
            sd::usm_password_key(k.a, password, out);
        });
        const size_t after_localize = stack_search::left_by(key, [&] {
            crypto::secret_bytes kul = sd::usm_localize(k.a, ku, engine, sizeof engine);
        });
        EXPECT_EQ(after_key, 0u) << k.name << ": words of the password or of Ku after usm_password_key";
        EXPECT_EQ(after_localize, 0u) << k.name << ": words of Ku after usm_localize";
    }
}
#else
TEST(SnmpUsm, KeyDerivationLeavesNoPasswordOrKeyOnTheStack) {
    GTEST_SKIP() << "searched only in an optimized build without a sanitizer (tests/crypto/stack_search.h)";
}
#endif
