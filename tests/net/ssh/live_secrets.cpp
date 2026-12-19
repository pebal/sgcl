//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A secret's plaintext held no longer than its use by a live connection
// (RULES 3.17; module review X2, DESIGN 1056): after a password login, a
// keyboard-interactive login and a publickey login, while both connections
// still live, the secret (the password, the answers, the key's seed) is in
// none of the connection's buffers on either side (the transport's read,
// write and compression buffers, the channels' buffers, every byte of
// their blocks' room), in no block freed during the exchange (the
// freed-block watch, freed_watch.h) and nowhere in managed memory
// (managed_scan.h, the collector parked). A passphrase typed into the
// session after the key login is the session's data: zeroed in the
// transport's buffers once its packet is acted on, while the channel's
// buffer keeps it until later data overwrites it or the channel goes (the
// page's "How it works"). Over a compressed connection the payloads after
// the authentication lie in the compressors' windows while it lives (their
// streams need them); a NEWKEYS that starts them anew and the connection's
// end leave none of them in a freed or a managed block (the compressors'
// states zeroed before they are replaced or let go).
#include <tests/net/ssh/helpers.h>
#include <tests/net/ssh/audit_helpers.h>
#include <tests/net/ssh/freed_watch.h>
#include <tests/managed_scan.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/core/collector.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/ssh/client_state.h>
#include <src/net/ssh/server_state.h>
#include <src/net/ssh/detail/conn.h>

#include <array>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
using namespace sgcl_ssh_audit;
namespace d = sgcl::net::ssh::detail;

namespace {
    constexpr std::string_view Password = "live-pw X2 Qm7#vL2!pa9Rt";
    constexpr std::string_view KbdOne = "live-kbd-one-Hx5Wq2Zr";
    constexpr std::string_view KbdTwo = "live-kbd-two-Jc8Np4Vb";
    constexpr std::string_view Passphrase = "live-passphrase-Ty6Lk3Ds";
    constexpr std::string_view Marker = "COMPRESSED-MARKER-1056-e4b1c9a7";
    // two more markers sharing no three bytes with it or each other (the
    // deflater would send a repeat as a match, not as literals)
    constexpr std::string_view MarkerGrow = "qz7Wgrowth9Lx4Vb2Nm8Kp3Jd6Hs";
    constexpr std::string_view MarkerKept = "Yt5Rkept0Fw1Ce8Gu3Ia7Oh2Ql6Zx";

    // A text as the deflater's symbol table keeps its literals: each byte
    // widened to 16 bits, little-endian (Deflater::_lit; DESIGN 1040: a
    // secret's encoded forms searched too)
    std::string widened(std::string_view s) {
        std::string w;
        for (char c : s) {
            w.push_back(c);
            w.push_back('\0');
        }
        return w;
    }

    // What the session's handler leaves the test: the server's connection
    // and its channel, held until the test lets the handler end
    struct Held {
        std::mutex m;
        std::condition_variable cv;
        tracked_ptr<d::SshConn> conn;
        tracked_ptr<d::ChannelImpl> channel;
        bool ready = false;
        bool release = false;
        bool got = false;   // the handler read what it expected
    };

    // How many patterns lie anywhere in a buffer's block, its room past the
    // size included (what a later write would overwrite): a transport's
    // buffer, a channel's data (d::CountedBytes, counted plain memory)
    template<class Buffer>
    size_t in_block(const Buffer& b, const std::vector<std::string_view>& patterns) {
        size_t n = 0;
        if (b.capacity() == 0) {
            return 0;
        }
        for (auto p : patterns) {
            n += ::memmem(b.data(), b.capacity(), p.data(), p.size()) != nullptr ? 1 : 0;
        }
        return n;
    }

    // The patterns in a connection's transport, and (channels) its channels
    size_t in_connection(const tracked_ptr<d::SshConn>& c, const std::vector<std::string_view>& patterns, std::string& where, bool channels = true) {
        size_t n = 0;
        auto look = [&](const auto& b, const char* name) {
            if (size_t k = in_block(b, patterns)) {
                n += k;
                where += std::string(name) + " ";
            }
        };
        look(c->t->rbuf, "rbuf");
        look(c->t->plain, "plain");
        look(c->t->wbuf, "wbuf");
        look(c->t->zbuf, "zbuf");
        for (uint32_t id = 0; channels && id < 8; ++id) {
            if (auto ch = c->channel(id)) {
                look(ch->in[0], "channel.in[0]");
                look(ch->in[1], "channel.in[1]");
            }
        }
        return n;
    }

    enum class Login { password, keyboard_interactive, publickey };

    // One login and a session that reads the input to its end; the
    // connections inspected while both live. Returns the patterns found:
    // in the buffers, in freed blocks, in managed memory; and (a key login)
    // the typed passphrase in the transports' buffers
    struct Found {
        size_t buffers = 0;
        size_t freed = 0;
        size_t managed = 0;
        size_t typed = 0;
        std::string where;
    };

    Found login_and_look(Login login, bool compression) {
        // the key both ends use (the client's, and the server's host key):
        // its seed is the secret of a key login
        net::ssh::private_key k = key("ed25519");
        std::string seed;
        {
            auto s = d::PrivateKeyAccess::key(k).ed25519->seed();
            seed.assign(reinterpret_cast<const char*>(s.bytes().data()), s.bytes().size());
        }
        // and the forms a signature works with (RFC 8032 §5.1.5): h =
        // SHA-512(seed), its first half (as hashed and as the clamped
        // scalar s) and its second half (the prefix)
        std::string hashed, scalar, prefix;
        {
            crypto::sha512 h;
            h.update(span<const byte>(reinterpret_cast<const byte*>(seed.data()), seed.size()));
            const auto dg = h.digest();
            hashed.assign(reinterpret_cast<const char*>(dg.data()), 32);
            prefix.assign(reinterpret_cast<const char*>(dg.data()) + 32, 32);
            scalar = hashed;
            scalar[0] = char(uint8_t(scalar[0]) & 248);
            scalar[31] = char((uint8_t(scalar[31]) & 127) | 64);
        }
        std::vector<std::string_view> secrets;
        switch (login) {
            case Login::password: secrets = {Password}; break;
            case Login::keyboard_interactive: secrets = {KbdOne, KbdTwo}; break;
            case Login::publickey: secrets = {seed, hashed, scalar, prefix}; break;
        }
        // over a compressed connection the passphrase, sent after the
        // authentication, lies in the compressors' windows while it lives
        const bool look_typed = !compression && login == Login::publickey;
        FreedPatterns fp;
        std::vector<managed_scan::bytes_t> mp;
        for (auto s : secrets) {
            fp.add(s);
            mp.emplace_back(s.begin(), s.end());
        }
        Found f;
        tracked_ptr held = make_tracked<Held>();
        net::ssh::server srv;
        srv.host_keys = {k};
        srv.compression = compression;
        srv.check_password = [](const sgcl::string& user, sgcl::string_view pw) { return user == "user" && pw == Password; };
        srv.check_keyboard_interactive = [](const sgcl::string& user, const vector<crypto::secret_text>& a) {
            return user == "user" && a.size() == 2 && a[0].as_string_view() == KbdOne && a[1].as_string_view() == KbdTwo;
        };
        srv.prompts = {net::ssh::prompt{sgcl::string("One: "), false}, net::ssh::prompt{sgcl::string("Two: "), false}};
        srv.check_public_key = [](const sgcl::string& user, const net::ssh::public_key&) { return user == "user"; };
        srv.handle([held](net::ssh::server_session s) {
            // a plain handler: its buffer on a thread's stack, zeroed
            std::array<char, 64> buf{};
            size_t got = 0;
            auto in = s.input();
            for (;;) {
                auto r = in.read(span<byte>(reinterpret_cast<byte*>(buf.data()) + got, buf.size() - got));
                if (!r || *r == 0) {
                    break;
                }
                got += *r;
            }
            const bool ok = std::string_view(buf.data(), got) == Passphrase || got == 0;
            crypto::detail::secure_zero(buf.data(), buf.size());
            tracked_ptr<d::ChannelImpl> ch = d::ServerSessionAccess::channel(s);
            {
                std::unique_lock g(held->m);
                held->conn = ch->conn;
                held->channel = ch;
                held->got = ok;
                held->ready = true;
            }
            (void)s.output().write(span<const byte>(reinterpret_cast<const byte*>("ok"), 2));
            std::unique_lock g(held->m);
            held->cv.wait_for(g, std::chrono::seconds(30), [&] { return held->release; });
        });
        LocalServer ls(srv);
        net::ssh::client::options o;
        o.user = "user";
        o.insecure_ignore_host_key = true;
        o.agent = false;
        o.timeout = 30 * second;
        o.compression = compression;
        if (login == Login::password) {
            o.password = crypto::secret_text(Password);
        } else if (login == Login::keyboard_interactive) {
            o.keyboard_interactive = [](const sgcl::string&, const sgcl::string&, const vector<net::ssh::prompt>&) {
                vector<crypto::secret_text> a;
                a.reserve(2);
                a.push_back(crypto::secret_text(KbdOne));
                a.push_back(crypto::secret_text(KbdTwo));
                return a;
            };
        } else {
            o.keys = {k};
        }
        {
            FreedWatch w(fp);
            f.managed = managed_scan::found_after(mp, [&] {
                auto c = net::ssh::client::connect(ls.address(), std::move(o));
                ASSERT_TRUE(c) << text(c.error().message());
                auto s = c->open_session();
                ASSERT_TRUE(s);
                ASSERT_TRUE(s->exec(sgcl::string("read")));
                if (login == Login::publickey) {
                    std::array<char, 64> typed{};
                    std::memcpy(typed.data(), Passphrase.data(), Passphrase.size());
                    ASSERT_TRUE(s->input().write(span<const byte>(reinterpret_cast<const byte*>(typed.data()), Passphrase.size())));
                    crypto::detail::secure_zero(typed.data(), typed.size());
                }
                ASSERT_TRUE(s->close_input());
                std::array<char, 2> ok{};
                auto r = s->output().read_full(span<byte>(reinterpret_cast<byte*>(ok.data()), ok.size()));
                ASSERT_TRUE(r && *r == 2) << "the handler's answer";
                tracked_ptr<d::SshConn> server_conn;
                {
                    std::unique_lock g(held->m);
                    ASSERT_TRUE(held->ready);
                    EXPECT_TRUE(held->got);
                    server_conn = held->conn;
                }
                // both connections idle: their buffers read in place
                {
                    std::string where;
                    f.buffers += in_connection(d::ClientAccess::conn(*c), secrets, where);
                    if (!where.empty()) {
                        f.where += "client: " + where;
                    }
                    where.clear();
                    f.buffers += in_connection(server_conn, secrets, where);
                    if (held->channel) {
                        f.buffers += in_block(held->channel->in[0], secrets);
                    }
                    if (!where.empty()) {
                        f.where += "server: " + where;
                    }
                }
                if (look_typed) {
                    // the typed passphrase: in neither transport, the
                    // packet that brought it acted on
                    std::string where;
                    const std::vector<std::string_view> typed = {Passphrase};
                    f.typed += in_connection(d::ClientAccess::conn(*c), typed, where, false);
                    f.typed += in_connection(server_conn, typed, where, false);
                    f.where += where;
                }
                {
                    std::unique_lock g(held->m);
                    held->release = true;
                    held->conn = nullptr;
                    held->channel = nullptr;
                }
                held->cv.notify_all();
                EXPECT_TRUE(s->wait());
                EXPECT_TRUE(c->close());
            });
            w.stop();
            f.freed = FreedWatch::blocks();
            if (f.freed) {
                f.where += "freed: " + FreedWatch::last();
            }
        }
        return f;
    }
}

TEST(SshLiveSecrets, APasswordLeavesNoBufferOfEitherSide) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    for (bool compression : {false, true}) {
        auto f = login_and_look(Login::password, compression);
        EXPECT_EQ(f.buffers, 0u) << "compression " << compression << ": " << f.where;
        EXPECT_EQ(f.freed, 0u) << "compression " << compression << ": " << f.where;
        EXPECT_EQ(f.managed, 0u) << "compression " << compression;
    }
}

TEST(SshLiveSecrets, KeyboardInteractiveAnswersLeaveNoBufferOfEitherSide) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    for (bool compression : {false, true}) {
        auto f = login_and_look(Login::keyboard_interactive, compression);
        EXPECT_EQ(f.buffers, 0u) << "compression " << compression << ": " << f.where;
        EXPECT_EQ(f.freed, 0u) << "compression " << compression << ": " << f.where;
        EXPECT_EQ(f.managed, 0u) << "compression " << compression;
    }
}

// A publickey login: the key's seed (the client's key, and the server's
// host key, one key here) and its SHA-512 expansion (the scalar, as hashed
// and clamped, and the prefix) in no buffer, freed block or managed block. The
// passphrase typed into the session after it: on the client it is sealed
// from the caller's memory, on the server opened in the read buffer and
// zeroed there once delivered to the channel (old code: found in the
// server's rbuf)
TEST(SshLiveSecrets, APublickeyLoginLeavesNoBufferOfEitherSide) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    for (bool compression : {false, true}) {
        auto f = login_and_look(Login::publickey, compression);
        EXPECT_EQ(f.buffers, 0u) << "compression " << compression << ": " << f.where;
        EXPECT_EQ(f.freed, 0u) << "compression " << compression << ": " << f.where;
        EXPECT_EQ(f.managed, 0u) << "compression " << compression;
        EXPECT_EQ(f.typed, 0u) << "compression " << compression << ": " << f.where;
    }
}

// zlib@openssh.com starts anew at each NEWKEYS once it has started (DESIGN
// 474): the states a key exchange replaces kept the payloads in their
// windows (the inflater's a plain block, the deflater's managed tables) and
// were let go unzeroed. Markers sent through a compressed connection, then
// enough data that both sides exchange keys again (rekey_bytes 64 KiB
// either way). The deflater keeps a payload's literals in its symbol table
// (Deflater::_lit) as 16-bit values, each byte followed by 0x00 (DESIGN
// 1040: the encoded forms searched too), from the first symbol of each
// payload on: MarkerGrow leads a 4 KiB payload, so the table grows under it
// (1024 symbols to 2048, 4096 and 8192, on both sides: the echo is the same
// payload) and each table the growth leaves holds it, which the wiping
// growth zeroes; MarkerKept ends a 6 KiB payload, past the 4105 symbols a
// later 4 KiB payload writes, so the table the NEWKEYS replaces holds it,
// which wipe() zeroes. Each marker, as sent and widened, in no freed block
// of 16 KiB or more (the inflater's window is 32 KiB; the channels'
// buffers, which keep the session's data until it is overwritten, hold at
// most two blocks of up to 8 KiB here, each payload echoed before the next
// is sent) and nowhere in managed memory while the connection still lives,
// the current windows and tables holding only what came after the NEWKEYS
// (old code: a freed block of 80 KiB and the marker in managed memory;
// round 1, DESIGN 1056 review D4: the package's library with wipe() leaving
// the symbol table, or with a growth that does not zero, fails here only
// through the widened forms)
TEST(SshLiveSecrets, ANewKeysZeroesTheCompressionStatesItReplaces) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    FreedPatterns fp;
    std::vector<managed_scan::bytes_t> mp;
    std::vector<std::string> names;
    for (auto m : {Marker, MarkerGrow, MarkerKept}) {
        const std::string wide = widened(m);
        fp.add(m);
        fp.add(wide);
        mp.emplace_back(m.begin(), m.end());
        mp.emplace_back(wide.begin(), wide.end());
        names.emplace_back(m);
        names.emplace_back(std::string(m) + " widened");
    }
    fp.min_block = 16 * 1024;
    net::ssh::server srv;
    srv.host_keys = {key("ed25519")};
    srv.compression = true;
    srv.rekey_bytes = 64 * 1024;
    srv.check_public_key = [](const sgcl::string& user, const net::ssh::public_key&) { return user == "user"; };
    srv.handle([](net::ssh::server_session s) {
        // echoes each block back: the markers cross both directions'
        // compressors
        std::array<char, 4096> buf{};
        auto in = s.input();
        auto out = s.output();
        for (;;) {
            auto r = in.read(span<byte>(reinterpret_cast<byte*>(buf.data()), buf.size()));
            if (!r || *r == 0) {
                break;
            }
            (void)out.write(span<const byte>(reinterpret_cast<const byte*>(buf.data()), *r));
        }
        crypto::detail::secure_zero(buf.data(), buf.size());
    });
    LocalServer ls(srv);
    auto o = client_options();
    o.compression = true;
    o.rekey_bytes = 64 * 1024;
    size_t managed = 0;
    size_t freed = 0;
    std::vector<size_t> which;
    uint64_t kex_before = 0, kex_after = 0;
    {
        FreedWatch w(fp);
        managed = managed_scan::found_after(
            mp,
            [&] {
                auto c = net::ssh::client::connect(ls.address(), o);
                ASSERT_TRUE(c) << text(c.error().message());
                auto conn = d::ClientAccess::conn(*c);
                auto s = c->open_session();
                ASSERT_TRUE(s);
                ASSERT_TRUE(s->exec(sgcl::string("echo")));
                std::array<char, 6144> block{};
                auto send_and_read = [&](size_t n) {
                    ASSERT_TRUE(s->input().write(span<const byte>(reinterpret_cast<const byte*>(block.data()), n)));
                    std::array<char, 6144> back{};
                    auto r = s->output().read_full(span<byte>(reinterpret_cast<byte*>(back.data()), n));
                    ASSERT_TRUE(r && *r == n);
                    crypto::detail::secure_zero(back.data(), back.size());
                };
                uint32_t x = 2463534242u;
                auto random = [&](size_t n) {
                    for (size_t i = 0; i < n; ++i) {
                        x ^= x << 13;
                        x ^= x >> 17;
                        x ^= x << 5;
                        block[i] = char(x);
                    }
                };
                std::memcpy(block.data(), Marker.data(), Marker.size());
                send_and_read(Marker.size());
                // MarkerGrow first in a 4 KiB payload: the tables grow
                // under it
                random(4096);
                std::memcpy(block.data(), MarkerGrow.data(), MarkerGrow.size());
                send_and_read(4096);
                // MarkerKept last in a 6 KiB payload: kept in the table
                // until the NEWKEYS
                random(6144);
                std::memcpy(block.data() + 6144 - MarkerKept.size(), MarkerKept.data(), MarkerKept.size());
                send_and_read(6144);
                crypto::detail::secure_zero(block.data(), block.size());
                kex_before = conn->kex_count();
                // incompressible blocks past rekey_bytes both ways, until a
                // key exchange has run (each side starts one at 64 KiB)
                for (int i = 0; i < 256 && conn->kex_count() < kex_before + 1; ++i) {
                    random(4096);
                    send_and_read(4096);
                }
                // and a few more after it: the new states in use
                for (int i = 0; i < 4; ++i) {
                    random(4096);
                    send_and_read(4096);
                }
                kex_after = conn->kex_count();
                ASSERT_TRUE(s->close_input());
                EXPECT_TRUE(s->wait());
                // the connection still lives here: the scan follows at once
            },
            &which);
        w.stop();
        freed = FreedWatch::blocks();
    }
    std::string found;
    for (size_t i : which) {
        found += "[" + names[i] + "] ";
    }
    EXPECT_GT(kex_after, kex_before) << "no key exchange ran";
    EXPECT_EQ(freed, 0u) << "a freed block held a marker: " << FreedWatch::last();
    EXPECT_EQ(managed, 0u) << "in managed memory after the NEWKEYS: " << found;
}

// A packet's head that length() decrypts in place (aes128-ctr with
// hmac-sha2-256, a MAC over the plaintext: the first 16 bytes) and that
// straddles the read buffer's end: the compaction moves the unread bytes to
// the front, and the head left at its old place is zeroed (DESIGN 1056,
// review D2; old code, the package's 389b3bb9e: the head's plaintext found
// at 65 493, past the moved copy that wipe_packet zeroes). A transport fed
// from a string, so that the straddle is certain: two IGNOREs fill
// 65 488 bytes of the 64 KiB buffer, then a keyboard-interactive
// INFO_RESPONSE of 96 bytes (its head at 65 488, 48 bytes of it in the
// buffer, the rest read after the compaction). After it is read and acted
// on (wipe_packet), the buffer's whole block holds none of its plaintext:
// the message number, the answers' count, the first answer's length and
// its first two bytes (the head's last 11 bytes), nor the answers
TEST(SshLiveSecrets, ACompactedPacketHeadLeavesNoPlaintextAtItsOldPlace) {
    auto keys = [](d::PacketKeys& k) {
        uint8_t key[64], iv[16], mk[64];
        for (int i = 0; i < 64; ++i) {
            key[i] = uint8_t(i * 7 + 1);
            mk[i] = uint8_t(i * 3);
        }
        for (int i = 0; i < 16; ++i) {
            iv[i] = uint8_t(0xA0 + i);
        }
        k.set(d::CipherKind::aes128_ctr, key, iv, d::MacKind::hmac_sha2_256, mk);
    };
    d::PacketKeys sender;
    keys(sender);
    // an IGNORE sealed to `total` bytes: 4 + length (a multiple of 16) +
    // the 32 bytes of the MAC; its payload 5 + k bytes and the padding 4
    // when k = total - 46
    uint32_t seq = 0;
    d::Bytes stream;
    for (size_t total : {size_t(32768), size_t(32720)}) {
        d::Bytes b;
        d::Writer w(b);
        w.u8(d::MsgIgnore).string(std::string(total - 46, 'x'));
        const size_t at = stream.size();
        sender.seal(seq++, b.data(), b.size(), stream);
        ASSERT_EQ(stream.size() - at, total);
    }
    ASSERT_EQ(stream.size(), 65488u);
    d::Bytes response;
    {
        d::Writer w(response);
        w.u8(d::MsgUserauthInfoResponse).u32(2).string(KbdOne).string(KbdTwo);
    }
    const size_t at = stream.size();
    sender.seal(seq++, response.data(), response.size(), stream);
    ASSERT_EQ(stream.size() - at, 96u);
    // the plaintext of the head (the payload's first 11 bytes) and the
    // answers
    const std::string head(reinterpret_cast<const char*>(response.data()), 11);
    const std::vector<std::string_view> patterns = {head, KbdOne, KbdTwo};
    auto f = feed(std::string(reinterpret_cast<const char*>(stream.data()), stream.size()));
    tracked_ptr c = make_tracked<d::ServerConn>(as_connection(f), server_settings());
    keys(*c->t->in);
    for (size_t total : {size_t(32768), size_t(32720)}) {
        auto p = c->co_read_packet().wait();
        ASSERT_TRUE(p);
        ASSERT_EQ(p->n, total - 46 + 5);
    }
    ASSERT_EQ(c->t->rpos, 65488u);
    ASSERT_EQ(c->t->rbuf.size(), 65536u);
    auto p = c->co_read_packet().wait();
    ASSERT_TRUE(p);
    ASSERT_EQ(p->n, response.size());
    EXPECT_EQ(0, std::memcmp(p->p, response.data(), response.size()));
    EXPECT_EQ(c->t->rpos, 96u) << "the packet was not read across a compaction";
    c->t->wipe_packet();   // as the read loop does once the packet is acted on
    std::string where;
    for (auto pat : patterns) {
        const void* hit = ::memmem(c->t->rbuf.data(), c->t->rbuf.capacity(), pat.data(), pat.size());
        if (hit) {
            where += "at " + std::to_string(static_cast<const uint8_t*>(hit) - c->t->rbuf.data()) + " ";
        }
    }
    EXPECT_TRUE(where.empty()) << "the plaintext in the read buffer's block " << where;
    crypto::detail::secure_zero(response.data(), response.size());
    c->fail_with(io::error(io::errc::closed, "test"));
}
