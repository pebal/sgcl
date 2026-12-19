//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the tests of the audit's repairs share (DESIGN 540, P8): a transport
// fed from a string whose writes are kept (or never taken until it closes),
// plaintext packets of the first exchange and the messages of a plaintext
// stream, certificates made here and signed by the test data's CA (critical
// options and principals of the test's choosing), and the server's
// authentication of one certificate driven without a socket. Only what the
// module had before the repairs is used, so that audit_fixes.cpp compiles
// against the unchanged headers too.
#pragma once

#include <tests/net/ssh/helpers.h>
#include <tests/expected_access.h>
#include <src/net/ssh/server_state.h>
#include <src/net/ssh/detail/wire.h>
#include <src/net/ssh/detail/cipher.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace sgcl_ssh_audit {
    using namespace sgcl;
    using namespace sgcl_ssh_test;
    namespace d = sgcl::net::ssh::detail;

    // A transport whose reads are the bytes of `input` (then the end) and
    // whose writes are kept; with `stall`, a write is not taken until
    // release() (or the transport's close, which fails it)
    class FeedConn final : public net::detail::ConnImpl {
    public:
        FeedConn(std::string input, bool stall, net::endpoint remote)
        : _in(std::move(input))
        , _stall(stall)
        , _remote(remote)
        , _gone(make_tracked<async::detail::ChannelState<void>>()) {
        }

        // The input's bytes read so far
        size_t taken() const noexcept {
            return _pos.load();
        }

        size_t input_size() const noexcept {
            return _in.size();
        }

        std::string written() const {
            std::lock_guard<std::mutex> g(_m);
            return _out;
        }

        // The writes taken from now on, the one waiting among them
        void release() {
            _stall.store(false);
            _gone->close();
        }

        expected<size_t, io::error> raw_read(span<byte> buffer) override {
            return _read(buffer);
        }

        async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> buffer) noexcept override {
            co_return _read(buffer);
        }

        expected<size_t, io::error> raw_write(span<const byte> data) override {
            if (_closed.load()) {
                return unexpected(io::error(io::errc::closed, "feed"));
            }
            if (_stall.load()) {
                return size_t(0);
            }
            _keep(data);
            return data.size();
        }

        expected<size_t, io::error> try_raw_write(span<const byte> data) override {
            return raw_write(data);
        }

        async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> data) noexcept override {
            if (_stall.load() && !_closed.load()) {
                co_await _gone->receive();   // release() or the close ends the wait
            }
            if (_closed.load()) {
                co_return unexpected(io::error(io::errc::closed, "feed"));
            }
            _keep(data);
            co_return data.size();
        }

        expected<void, io::error> close() noexcept override {
            if (!_closed.exchange(true)) {
                _gone->close();   // closed once: release() may have closed it before
            }
            return {};
        }

        bool is_closed() const noexcept override {
            return _closed.load();
        }

        expected<void, io::error> close_write() override {
            return {};
        }

        void set_deadline(int, time_point) noexcept override {
        }

        time_point deadline(int) const noexcept override {
            return time_point();
        }

        net::endpoint remote_endpoint() const noexcept override {
            return _remote;
        }

        sgcl::string describe() const noexcept override {
            return sgcl::string("feed");
        }

    private:
        size_t _read(span<byte> buffer) {
            const size_t at = _pos.load();
            const size_t n = std::min(buffer.size(), _in.size() - at);
            std::copy(_in.data() + at, _in.data() + at + n, reinterpret_cast<char*>(buffer.data()));
            _pos.store(at + n);
            return n;
        }

        void _keep(span<const byte> data) {
            std::lock_guard<std::mutex> g(_m);
            _out.append(reinterpret_cast<const char*>(data.data()), data.size());
        }

        const std::string _in;
        std::atomic<bool> _stall;
        const net::endpoint _remote;
        tracked_ptr<async::detail::ChannelState<void>> _gone;
        std::atomic<size_t> _pos{0};
        std::atomic<bool> _closed{false};
        mutable std::mutex _m;
        std::string _out;
    };

    inline net::endpoint endpoint_of(const char* address, uint16_t port = 50000) {
        return net::endpoint(*net::ip_address::parse(sgcl::string(address)), port);
    }

    inline tracked_ptr<FeedConn> feed(std::string input = std::string(), bool stall = false, net::endpoint remote = endpoint_of("127.0.0.1")) {
        return make_tracked<FeedConn>(std::move(input), stall, remote);
    }

    inline net::connection as_connection(const tracked_ptr<FeedConn>& f) {
        return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(f));
    }

    // A packet of the first exchange (no keys)
    inline std::string plain_packet(const d::Bytes& payload) {
        d::PacketKeys none;
        d::Bytes out;
        none.seal(0, payload.data(), payload.size(), out);
        return std::string(reinterpret_cast<const char*>(out.data()), out.size());
    }

    // The message numbers of a stream of plaintext packets, in order (a
    // packet cut short at the end left out)
    inline std::vector<uint8_t> messages_of(const std::string& stream, size_t at = 0) {
        std::vector<uint8_t> out;
        while (at + 5 <= stream.size()) {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(stream.data() + at);
            const uint32_t len = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
            if (len < 2 || at + 4 + len > stream.size()) {
                break;
            }
            const uint8_t pad = p[4];
            if (size_t(pad) + 1 < len) {
                out.push_back(p[5]);
            }
            at += 4 + len;
        }
        return out;
    }

    inline size_t count_of(const std::vector<uint8_t>& messages, uint8_t m) {
        return size_t(std::count(messages.begin(), messages.end(), m));
    }

    // An OpenSSH certificate (PROTOCOL.certkeys) of a test key, signed by the
    // test data's CA: its type, principals, critical options and extensions
    // (names, empty values) as given, valid from 0 to forever
    inline net::ssh::public_key make_cert(net::ssh::certificate_type type, const std::vector<std::string>& principals,
                                          const std::vector<std::pair<std::string, std::string>>& critical = {}, const std::string& certified = "ed25519",
                                          const std::vector<std::string>& extensions = {}) {
        auto plain = key(certified).public_key().bytes();   // string "ssh-ed25519", string the point
        d::Reader pr(reinterpret_cast<const uint8_t*>(plain.data()), plain.size());
        (void)pr.string();
        const d::Span point = pr.string();
        d::Bytes b;
        d::Writer w(b);
        w.string("ssh-ed25519-cert-v01@openssh.com");
        w.string(std::string(32, 'n'));   // the nonce
        w.string(point);
        w.u64(42);
        w.u32(type == net::ssh::certificate_type::host ? 2 : 1);
        w.string("audit");
        d::Bytes names;
        d::Writer nw(names);
        for (const auto& p : principals) {
            nw.string(p);
        }
        w.string(names);
        w.u64(0).u64(UINT64_MAX);
        d::Bytes options;
        d::Writer ow(options);
        for (const auto& [name, value] : critical) {
            ow.string(name);
            if (value.empty()) {
                ow.string("");
            } else {
                d::Bytes inner;
                d::Writer iw(inner);
                iw.string(value);
                ow.string(inner);
            }
        }
        w.string(options);
        d::Bytes ext;
        d::Writer ew(ext);
        for (const auto& name : extensions) {
            ew.string(name).string("");
        }
        w.string(ext);
        w.string("");   // reserved
        auto ca = key("ca").public_key().bytes();
        w.string(ca.data(), ca.size());
        auto sig = key("ca").sign(span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size()));
        w.string(sig.data(), sig.size());
        auto k = net::ssh::public_key::from_bytes(span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size()));
        return value_of(k);   // a blob the parser refuses ends the test, never an empty key returned
    }

    inline d::Bytes service_request() {
        d::Bytes b;
        d::Writer w(b);
        w.u8(d::MsgServiceRequest).string("ssh-userauth");
        return b;
    }

    inline d::Bytes password_request(const std::string& user, const std::string& password) {
        d::Bytes b;
        d::Writer w(b);
        w.u8(d::MsgUserauthRequest).string(user).string("ssh-connection").string("password").boolean(false).string(password);
        return b;
    }

    inline d::Bytes kbd_request(const std::string& user) {
        d::Bytes b;
        d::Writer w(b);
        w.u8(d::MsgUserauthRequest).string(user).string("ssh-connection").string("keyboard-interactive").string("").string("");
        return b;
    }

    // A publickey request signed by the test key `signer` over the session
    // id (RFC 4252 §7)
    inline d::Bytes publickey_request(const d::Bytes& session_id, const std::string& user, const net::ssh::public_key& k, const std::string& signer = "ed25519") {
        const std::string alg(k.type_name().as_string_view());
        auto blob = k.bytes();
        d::Bytes data;
        d::Writer dw(data);
        dw.string(session_id);
        dw.u8(d::MsgUserauthRequest).string(user).string("ssh-connection").string("publickey").boolean(true).string(alg).string(blob.data(), blob.size());
        auto sig = key(signer).sign(span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()));
        d::Bytes b;
        d::Writer w(b);
        w.u8(d::MsgUserauthRequest).string(user).string("ssh-connection").string("publickey").boolean(true).string(alg).string(blob.data(), blob.size());
        w.string(sig.data(), sig.size());
        return b;
    }

    inline tracked_ptr<d::ServerSettings> server_settings() {
        tracked_ptr cfg = make_tracked<d::ServerSettings>();
        cfg->host_keys = {key("ed25519")};
        cfg->max_auth_tries = 6;
        cfg->prompts = {net::ssh::prompt{sgcl::string("Password: "), false}};
        cfg->on_error = [](const sgcl::string&) {};
        return cfg;
    }

    // The server's authentication over the messages given (each as it would
    // come from the read loop), the client at `from`: its result
    inline expected<void, io::error> server_auth(const tracked_ptr<d::ServerSettings>& cfg, const std::vector<d::Bytes>& messages, net::endpoint from = endpoint_of("127.0.0.1")) {
        auto f = feed(std::string(), false, from);
        tracked_ptr c = make_tracked<d::ServerConn>(as_connection(f), cfg);
        c->session_id = d::Bytes(32, 7);
        for (const auto& m : messages) {
            EXPECT_TRUE(c->auth_inbox.try_send(sgcl::string(std::string_view(reinterpret_cast<const char*>(m.data()), m.size()))));
        }
        c->auth_inbox.close();
        auto r = d::co_server_auth(c).wait();
        c->fail_with(io::error(io::errc::closed, "test"));
        return r;
    }

    // Whether the server lets `user` in with a certificate of the ed25519
    // test key, from `from`, its callback `check`
    inline bool cert_login(const net::ssh::public_key& cert, const std::string& user, net::endpoint from,
                           function<net::ssh::authorization(const sgcl::string&, const net::ssh::public_key&)> check) {
        auto cfg = server_settings();
        cfg->check_public_key = check;
        d::Bytes sid(32, 7);
        return server_auth(cfg, {service_request(), publickey_request(sid, user, cert)}, from).has_value();
    }

    // A callback that trusts every certificate the test CA signed, whoever
    // it names: what a program writes that checks the authority alone
    inline function<bool(const sgcl::string&, const net::ssh::public_key&)> trusts_ca() {
        auto ca = pub("ca.pub");
        return [ca](const sgcl::string&, const net::ssh::public_key& k) {
            auto c = k.certificate();
            return c.has_value() && c->signature_key == ca;
        };
    }

    // Until `done()` or `cap`, looked at every 10 ms: done()'s last answer.
    // The default cap is a net (RULES, tests under load), not a measure
    template<class F>
    bool eventually(F done, std::chrono::milliseconds cap = std::chrono::milliseconds(30000)) {
        const auto end = std::chrono::steady_clock::now() + cap;
        while (!done()) {
            if (std::chrono::steady_clock::now() >= end) {
                return done();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return true;
    }

    // Until `value()` has not changed for `still`, or `cap`: its last value
    template<class F>
    auto settled(F value, std::chrono::milliseconds still = std::chrono::milliseconds(300), std::chrono::milliseconds cap = std::chrono::milliseconds(20000)) {
        const auto end = std::chrono::steady_clock::now() + cap;
        auto last = value();
        auto since = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            auto now = value();
            if (now != last) {
                last = now;
                since = std::chrono::steady_clock::now();
            } else if (std::chrono::steady_clock::now() - since >= still) {
                break;
            }
        }
        return last;
    }
}
