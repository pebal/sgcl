//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The drop harness's makers of net's other services (tests/drop/row.h):
// ssh and sftp, grpc, json-rpc, snmp, ntp, socks5, the name server, mDNS
// and DNS-SD, ACME, S3, WebDAV, and the keys whose close() zeroes them.
#include <tests/drop/makers.h>

#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/exec.h>
#include <sgcl/io/functions.h>
#include <sgcl/net/acme.h>
#include <sgcl/net/dkim.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/test.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net/mdns.h>
#include <sgcl/net/ntp.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/oidc.h>
#include <sgcl/net/s3.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/sftp.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net/socks5_server.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/webdav.h>

#include <atomic>
#include <chrono>

#include <unistd.h>
#include <string>

using namespace sgcl;

namespace {
    using back_ptr = tracked_ptr<void>;
    using drop_makers::peer;

    std::atomic<unsigned> serial{0};

    std::string loopback(const net::listener& l) {
        return "127.0.0.1:" + std::to_string(l.local_endpoint().port());
    }

    struct hello {
        string name;
        void describe(field_list& f) {
            f.add("name", name).number(1);
        }
    };

    net::ssh::server ssh_server(back_ptr back, std::string root) {
        net::ssh::server srv;
        srv.host_keys = {net::ssh::private_key::generate()};
        srv.check_password = [](const string&, string_view password) { return password == "secret"; };
        srv.handle([back, root](net::ssh::server_session s) -> async::task<> {
            (void)back;
            if (s.subsystem() == "sftp") {
                (void)co_await net::sftp::async_serve(s, string(root));
                co_return;
            }
            // a shell that reads until its client goes
            tracked_ptr room = make_tracked<array<byte, 256>>();
            while (auto n = co_await s.input().async_read(slice<byte>(room, room->data(), room->size()))) {
                if (!*n) {
                    break;
                }
            }
        });
        return srv;
    }

    // A server whose shell handler hands its session's window_changes()
    // channel to the case through `handoff` and does not keep it
    net::ssh::server ssh_window_server(async::channel<async::receive_channel<void>> handoff) {
        net::ssh::server srv;
        srv.host_keys = {net::ssh::private_key::generate()};
        srv.check_password = [](const string&, string_view password) { return password == "secret"; };
        srv.handle([handoff](net::ssh::server_session s) -> async::task<> {
            (void)handoff.try_send(s.window_changes());
            tracked_ptr room = make_tracked<array<byte, 256>>();
            while (auto n = co_await s.input().async_read(slice<byte>(room, room->data(), room->size()))) {
                if (!*n) {
                    break;
                }
            }
        });
        return srv;
    }

    using window_handoff = drop::node<async::channel<async::receive_channel<void>>>;

    net::ssh::client::options ssh_options() {
        net::ssh::client::options o;
        o.user = "ann";
        o.password = "secret";
        o.insecure_ignore_host_key = true;
        return o;
    }

    void ssh_fixture(drop::fixture& f) {
        net::ssh::server srv = ssh_server(back_ptr(), f.dir);
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        f.address = loopback(l);
        f.hold(srv);
        f.hold(l);
        f.at_end(async::spawn(srv.async_serve(l)), [srv](auto& serving) mutable {
            srv.close();
            (void)serving.wait();
        });
    }

    // A channel whose client lets an idle connection go after 300 ms (90 s
    // by default) and a won dial's timer after 1 s (30 s by default, the
    // harness's net: net_http_client's note): what is left after that is
    // what counts
    net::grpc::channel::options grpc_options() {
        net::http::client web;
        web.idle_timeout = std::chrono::milliseconds(300);
        web.connect_timeout = std::chrono::seconds(1);
        net::grpc::channel::options o;
        o.client = web;
        return o;
    }

    net::grpc::server grpc_server(back_ptr back, bool health = false) {
        net::grpc::server srv({.health = health});
        srv.unary<hello, hello>("/demo.Greeter/Hello", [back](net::grpc::context, hello h) {
            (void)back;
            return hello{"hello, " + h.name};
        });
        srv.server_streaming<hello, hello>("/demo.Greeter/Many", [back](net::grpc::context, hello, async::channel<hello> out)
                                                                      -> async::task<expected<void, net::grpc::error>> {
            (void)back;
            (void)co_await out.send(hello{"first"});
            // the stream stays open past the longest net (300 s under the
            // thread sanitizer), the client_call row's state (DESIGN 1516)
            co_await async::sleep(std::chrono::hours(1));
            co_return expected<void, net::grpc::error>();
        });
        return srv;
    }

    net::snmp::user snmp_user() {
        return net::snmp::user{.name = "ops", .auth = net::snmp::auth::sha256, .auth_password = "authpass123",
                               .privacy = net::snmp::privacy::aes128, .privacy_password = "privpass123"};
    }
}

namespace drop_makers {
    // ---- ssh, sftp ----
    void net_ssh_server(drop::ctx& c) {
        net::ssh::server srv = ssh_server(c.back(), c.fix().dir);
        // the version line begun waits under login_grace_time, 120 s, inside
        // the net of the thread sanitizer's build (300 s): an hour keeps the
        // connection past it (DESIGN 1516)
        srv.login_grace_time = std::chrono::hours(1);
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(l));
        peer(c, l.local_endpoint().port(), "SSH-2.0-drop");   // the version line, its end to come
        c.keep(srv);
        c.keep(l);
        c.keep(std::move(serving));
    }

    void net_ssh_setup(drop::fixture& f) {
        ssh_fixture(f);
    }

    void net_ssh_client(drop::ctx& c) {
        auto cl = net::ssh::client::connect(string(c.fix().address), ssh_options());
        ASSERT_TRUE(cl) << cl.error().message();
        c.keep(*cl);
    }

    // A session with a shell running on the fixture's server
    void net_ssh_session(drop::ctx& c) {
        auto cl = net::ssh::client::connect(string(c.fix().address), ssh_options());
        ASSERT_TRUE(cl) << cl.error().message();
        auto s = cl->open_session();
        ASSERT_TRUE(s) << s.error().message();
        ASSERT_TRUE(s->shell());
        c.keep(*cl);
        c.keep(*s);
    }

    void net_sftp_client(drop::ctx& c) {
        auto fs = net::sftp::client::connect(string(c.fix().address), ssh_options());
        ASSERT_TRUE(fs) << fs.error().message();
        c.keep(*fs);
    }

    void net_sftp_file(drop::ctx& c) {
        auto fs = net::sftp::client::connect(string(c.fix().address), ssh_options());
        ASSERT_TRUE(fs) << fs.error().message();
        auto f = fs->open("/remote.bin", io::open_flags::write | io::open_flags::create);
        ASSERT_TRUE(f) << f.error().message();
        c.keep(*fs);
        c.keep(*f);
    }

    // ssh-agent of the system, on a socket of the row's directory
    void net_ssh_agent_setup(drop::fixture& f) {
        const std::string sock = f.dir + "/agent.sock";
        io::command agent("/usr/bin/ssh-agent", "-D", "-a", string(sock));
        auto started = agent.start();
        ASSERT_TRUE(started) << started.error().message();
        f.address = sock;
        f.at_end(std::move(agent), [](io::command& a) {
            (void)a.process.kill();
            (void)a.wait();
        });
        for (int i = 0; i < 3000 && !io::stat(string(sock)); ++i) {
            async::sleep(std::chrono::milliseconds(10)).wait();
        }
    }

    // The fixture's server hands the case each session's window_changes()
    // channel (f.extra: the hand-over channel)
    void net_ssh_server_session_window_changes_setup(drop::fixture& f) {
        async::channel<async::receive_channel<void>> handoff(1);
        net::ssh::server srv = ssh_window_server(handoff);
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        f.address = loopback(l);
        f.hold(srv);
        f.hold(l);
        f.extra = tracked_ptr<void>(make_tracked<window_handoff>(std::in_place, handoff));
        f.at_end(async::spawn(srv.async_serve(l)), [srv](auto& serving) mutable {
            srv.close();
            (void)serving.wait();
        });
    }

    // A session with a terminal, its window_changes() channel taken by the
    // case and dropped open; the client closed by the maker, so that the
    // session ends (its handler returns) and only the channel is the case's
    // (a client dropped unclosed is net::ssh::client's row)
    void net_ssh_server_session_window_changes(drop::ctx& c) {
        auto* handoff = static_cast<window_handoff*>(c.fix().extra.get());   // the fixture keeps it for the run
        auto cl = net::ssh::client::connect(string(c.fix().address), ssh_options());
        ASSERT_TRUE(cl) << cl.error().message();
        auto s = cl->open_session();
        ASSERT_TRUE(s) << s.error().message();
        ASSERT_TRUE(s->request_pty());
        ASSERT_TRUE(s->shell());
        auto changes = handoff->value.receive().wait();
        ASSERT_TRUE(changes);
        (void)cl->close();
        c.keep(*changes);
    }

    void net_ssh_agent(drop::ctx& c) {
        auto a = net::ssh::agent::connect(string(c.fix().address));
        ASSERT_TRUE(a) << a.error().message();
        c.keep(*a);
    }

    void net_ssh_private_key(drop::ctx& c) {
        c.keep(net::ssh::private_key::generate());
    }

    // ---- grpc ----
    void net_grpc_server(drop::ctx& c) {
        net::grpc::server srv = grpc_server(c.back());
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(l));
        // the whole client preface: the magic, an empty SETTINGS and the
        // acknowledgement of the server's SETTINGS (sent when the server's
        // connection starts, before it reads a frame), so that the
        // connection is open and idle under idle_timeout (120 s, past the
        // plain build's net, inside the thread sanitizer's: a limit the page
        // names, as no field of the grpc server sets it): a preface cut
        // short waits under the http server's read_header_timeout (10 s)
        // and a SETTINGS left unacknowledged under settings_timeout (10 s),
        // each ending within the net, and the grpc server sets neither
        // (DESIGN 1516)
        static constexpr char preface[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n"
                                          "\x00\x00\x00\x04\x00\x00\x00\x00\x00"    // SETTINGS, empty
                                          "\x00\x00\x00\x04\x01\x00\x00\x00\x00";   // SETTINGS with ACK
        peer(c, l.local_endpoint().port(), std::string_view(preface, sizeof(preface) - 1));
        c.keep(srv);
        c.keep(l);
        c.keep(std::move(serving));
    }

    void net_grpc_setup(drop::fixture& f) {
        net::grpc::server srv = grpc_server(back_ptr());
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        f.address = "http://" + loopback(l);
        f.hold(srv);
        f.hold(l);
        f.at_end(async::spawn(srv.async_serve(l)), [srv](auto& serving) mutable {
            srv.close();
            (void)serving.wait();
        });
    }

    // A channel with its connection open after a call
    void net_grpc_channel(drop::ctx& c) {
        net::grpc::channel ch(string(c.fix().address), grpc_options());
        auto r = ch.call<hello, hello>("/demo.Greeter/Hello", hello{"drop"});
        ASSERT_TRUE(r) << r.error().message();
        c.keep(ch);
    }

    // The fixture's server with the health service
    void net_grpc_watch_health_setup(drop::fixture& f) {
        net::grpc::server srv = grpc_server(back_ptr(), true);
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        f.address = "http://" + loopback(l);
        f.hold(srv);
        f.hold(l);
        f.at_end(async::spawn(srv.async_serve(l)), [srv](auto& serving) mutable {
            srv.close();
            (void)serving.wait();
        });
    }

    // A watch of the server's status, its first status received, the
    // channel and the grpc channel dropped without a stop or a close
    void net_grpc_watch_health(drop::ctx& c) {
        net::grpc::channel ch(string(c.fix().address), grpc_options());
        auto statuses = net::grpc::watch_health(ch);
        ASSERT_TRUE(statuses.receive().wait());
        c.keep(ch);
        c.keep(statuses);
    }

    // A server stream begun and not read to its end
    void net_grpc_client_call(drop::ctx& c) {
        net::grpc::channel ch(string(c.fix().address), grpc_options());
        auto call = ch.server_stream<hello, hello>("/demo.Greeter/Many", hello{"drop"});
        c.keep(ch);
        c.keep(std::move(call));
    }

    // ---- json-rpc ----
    void net_jsonrpc_peer(drop::ctx& c) {
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        auto accepted = async::spawn(l.async_accept());
        auto near = net::tcp::connect(l.local_endpoint().to_string());
        ASSERT_TRUE(near);
        auto far = accepted.wait();
        ASSERT_TRUE(far);
        net::jsonrpc::methods m;
        m.add("echo", [back = c.back()](const encoding::json& p) -> expected<encoding::json, net::jsonrpc::error> {
            (void)back;
            return p;
        });
        net::jsonrpc::peer::options o;
        o.methods = m;
        net::jsonrpc::peer server = net::jsonrpc::peer::connect(*far, o);
        net::jsonrpc::peer client = net::jsonrpc::peer::connect(*near);
        (void)l.close();
        c.keep(server);
        c.keep(client);
    }

    // ---- snmp ----
    void net_snmp_agent(drop::ctx& c) {
        net::snmp::agent a;
        a.users = {snmp_user()};
        a.set(net::snmp::oid("1.3.6.1.4.1.99999.2.0"), [back = c.back()] {
            (void)back;
            return net::snmp::value::gauge32(42);
        });
        net::udp::socket u = net::udp::bind("127.0.0.1:0").value();
        auto serving = async::spawn(a.async_serve(u));
        c.keep(a);
        c.keep(u);
        c.keep(std::move(serving));
    }

    void net_snmp_client_setup(drop::fixture& f) {
        net::snmp::agent a;
        a.users = {snmp_user()};
        net::udp::socket u = net::udp::bind("127.0.0.1:0").value();
        f.address = std::string(u.local_endpoint().to_string().as_string_view());
        f.hold(a);
        f.hold(u);
        f.at_end(async::spawn(a.async_serve(u)), [a](auto& serving) mutable {
            a.close();
            (void)serving.wait();
        });
    }

    void net_snmp_client(drop::ctx& c) {
        auto cl = net::snmp::client::connect(string(c.fix().address), {.user = snmp_user()});
        ASSERT_TRUE(cl) << cl.error().message();
        c.keep(*cl);
    }

    void net_snmp_trap_receiver(drop::ctx& c) {
        auto rx = net::snmp::trap_receiver::listen("127.0.0.1:0", {.users = {snmp_user()}});
        ASSERT_TRUE(rx) << rx.error().message();
        c.keep(*rx);
    }

    // ---- ntp ----
    void net_ntp_server(drop::ctx& c) {
        net::ntp::server srv;
        net::udp::socket u = net::udp::bind("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(u));
        c.keep(srv);
        c.keep(u);
        c.keep(std::move(serving));
    }

    // ---- socks5 ----
    void net_socks5_server(drop::ctx& c) {
        net::socks5::server srv;
        srv.allow_anonymous = true;   // open: a test of a server dropped unclosed, not of who is served (DESIGN 1465)
        // the peer's greeting waits under the handshake's timeout: the
        // default 30 s closed the half-greeted client within the net, so
        // that a count taken late lacked what one taken early had (DESIGN
        // 1516); an hour keeps it past the net, the same at every count
        srv.timeout = std::chrono::hours(1);
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(l));
        peer(c, l.local_endpoint().port(), std::string("\x05\x01", 2));   // a greeting, its methods to come
        c.keep(srv);
        c.keep(l);
        c.keep(std::move(serving));
    }

    // ---- the name server ----
    void net_dns_name_server(drop::ctx& c) {
        net::dns::name_server ns;
        net::udp::socket u = net::udp::bind("127.0.0.1:0").value();
        auto serving = async::spawn(ns.async_serve(u));
        c.keep(ns);
        c.keep(u);
        c.keep(std::move(serving));
    }

    void net_dns_tsig_key(drop::ctx& c) {
        c.keep(net::dns::tsig_key("k.:AAAAAAAAAAAAAAAAAAAAAA=="));
    }

    // ---- mdns, dns-sd: on the loopback alone ----
    net::mdns::options mdns_on_loopback() {
        net::mdns::options o;
        auto all = net::interfaces();
        if (all) {
            for (auto& i : *all) {
                if (i.loopback && i.up && i.multicast) {
                    o.interfaces.push_back(i);
                    break;
                }
            }
        }
        return o;
    }

    void net_mdns_responder(drop::ctx& c) {
        auto o = mdns_on_loopback();
        o.host = string("sgcl-drop-" + std::to_string(::getpid()) + "-" + std::to_string(serial++));
        auto r = net::mdns::responder::start(o);
        ASSERT_TRUE(r) << r.error().message();
        c.keep(*r);
    }

    void net_dns_sd_browser(drop::ctx& c) {
        auto b = net::dns_sd::browse(string("_sgcl-drop._tcp"), mdns_on_loopback());
        ASSERT_TRUE(b) << b.error().message();
        c.keep(*b);
    }

    // ---- acme ----
    void net_acme_test_server(drop::ctx& c) {
        c.keep(net::acme::test_server());
    }

    void net_acme_setup(drop::fixture& f) {
        auto& ca = f.own<net::acme::test_server>();
        f.address = std::string(ca.directory_url().as_string_view());
    }

    // A manager with no names, its directory the fixture's test CA
    void net_acme_manager(drop::ctx& c) {
        net::acme::manager::options o;
        o.directory_url = string(c.fix().address);
        o.accept_terms = true;
        net::acme::manager m(o);
        c.keep(m);
    }

    void net_acme_account_key(drop::ctx& c) {
        c.keep(net::acme::account_key());
    }

    net::http::client holders_http(drop::ctx& c);

    // A parse of each document on a worker, which then holds its worker
    // until every worker has taken one of these tasks (or 500 ms passed):
    // the tasks lie on distinct workers
    async::task<> parse_on_a_worker(tracked_ptr<std::atomic<unsigned>> started, unsigned all, vector<string> docs) {
        for (auto& d : docs) {
            (void)encoding::json::parse(d.as_string_view());
        }
        started->fetch_add(1);
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        while (started->load() < all && std::chrono::steady_clock::now() < end) {
        }
        co_return;
    }

    // The keys of the documents a holder's answers carry, put into every
    // worker's table of JSON keys before the warm-up (encoding's scratch
    // of a thread, src/encoding/json.cpp _shared_key: a key met is kept in
    // the thread's table, a string, for the next parse on that thread).
    // Without it the case's parse may fall on a worker that never read
    // those keys, whose table then keeps them: strings the case did not
    // leave, counted against an unmarked row
    void warm_json_keys(const vector<string>& docs) {
        const unsigned all = async::scheduler::workers();
        tracked_ptr<std::atomic<unsigned>> started = make_tracked<std::atomic<unsigned>>(0u);
        vector<async::task<>> tasks;
        for (unsigned i = 0; i < all; ++i) {
            tasks.push_back(async::spawn(parse_on_a_worker(started, all, docs)));
        }
        for (auto& t : tasks) {
            t.wait();
        }
    }

    // The fixture's test CA, its directory read once on every worker
    // (warm_json_keys)
    void net_acme_client_setup(drop::fixture& f) {
        net_acme_setup(f);
        net::http::client web;
        auto d = web.get(string(f.address));
        ASSERT_TRUE(d) << d.error().message();
        auto text = d->text();
        ASSERT_TRUE(text) << text.error().message();
        web.close();
        warm_json_keys(vector<string>{*text});
    }

    // A client of the fixture's test CA, its directory asked for: an idle
    // connection in the pool of its HTTP client, the program's (holders'
    // note below)
    void net_acme_client(drop::ctx& c) {
        net::acme::client::options o;
        o.http = holders_http(c);
        net::acme::client a(string(c.fix().address), net::acme::account_key(), o);
        auto d = a.directory();
        ASSERT_TRUE(d) << d.error().message();
        c.keep(a);
    }

    // ---- the holders of an http::client (DESIGN 1351) ----
    // Each holder is made through a client of the program's with the
    // idle and connect timeouts of net_http_client's row (its note: an
    // idle connection's timer, a won dial's deadline), and does one
    // exchange, which leaves an idle connection in that client's pool. In
    // the cycle case the client's dial captures the program's object
    // (ctx::back()): the holder, held by that object, keeps the client,
    // whose dial reaches back to it (RULES 11.10, DESIGN 1351)
    net::http::client holders_http(drop::ctx& c) {
        net::http::client web;
        web.idle_timeout = std::chrono::milliseconds(300);
        web.connect_timeout = std::chrono::seconds(1);
        web.dial = [back = c.back()](const net::url& u, async::stop_token stop) {
            (void)back;
            return net::tcp::async_connect(string::concat(u.hostname(), ":", std::to_string(u.effective_port())), stop);
        };
        return web;
    }

    // A server of what the holders ask: a JSON-RPC call, a WebDAV file, an
    // OpenID provider's discovery (its issuer the fixture's address) and
    // keys, a token endpoint and introspection
    constexpr const char* HoldersRpc = "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":3}";
    constexpr const char* HoldersToken = "{\"access_token\":\"at\",\"token_type\":\"Bearer\",\"expires_in\":3600}";
    constexpr const char* HoldersIntrospect = "{\"active\":true,\"sub\":\"ann\"}";

    void holders_setup(drop::fixture& f) {
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        f.port = l.local_endpoint().port();
        f.address = "http://127.0.0.1:" + std::to_string(f.port);
        const string issuer = string(f.address);
        net::http::server srv;
        srv.route("POST /rpc", [](net::http::request, net::http::response_writer w) {
            w.set_header("Content-Type", "application/json");
            w.write(string(HoldersRpc));
        });
        srv.route("GET /dav/hello.txt", [](net::http::request, net::http::response_writer w) { w.write("hello"); });
        srv.route("GET /.well-known/openid-configuration", [issuer](net::http::request, net::http::response_writer w) {
            w.set_header("Content-Type", "application/json");
            w.write(string::concat("{\"issuer\":\"", issuer, "\",\"jwks_uri\":\"", issuer, "/keys\"}"));
        });
        srv.route("POST /token", [](net::http::request, net::http::response_writer w) {
            w.set_header("Content-Type", "application/json");
            w.write(string(HoldersToken));
        });
        srv.route("POST /introspect", [](net::http::request, net::http::response_writer w) {
            w.set_header("Content-Type", "application/json");
            w.write(string(HoldersIntrospect));
        });
        f.hold(srv);
        f.hold(l);
        f.at_end(async::spawn(srv.async_serve(l)), [srv](auto& serving) mutable {
            srv.close();
            (void)serving.wait();
        });
        warm_json_keys(vector<string>{string(HoldersRpc), string(HoldersToken), string(HoldersIntrospect),
                                      string::concat("{\"issuer\":\"", issuer, "\",\"jwks_uri\":\"", issuer, "/keys\"}")});
    }

    void net_jsonrpc_client(drop::ctx& c) {
        net::jsonrpc::client rpc(string(c.fix().address + "/rpc"), holders_http(c));
        auto r = rpc.call("sum");
        ASSERT_TRUE(r) << r.error().message();
        c.keep(rpc);
    }

    void net_webdav_client(drop::ctx& c) {
        net::webdav::client d(string(c.fix().address + "/dav/"), holders_http(c));
        auto r = d.read("/hello.txt");
        ASSERT_TRUE(r) << r.error().message();
        c.keep(d);
    }

    void net_oidc_provider(drop::ctx& c) {
        auto p = net::oidc::provider::discover(string(c.fix().address), holders_http(c));
        ASSERT_TRUE(p) << p.error().message();
        c.keep(*p);
    }

    // The introspection's way: one token asked about through the
    // middleware, the answer cached
    void net_oidc_bearer_auth(drop::ctx& c) {
        net::oauth2::config cfg;
        cfg.client_id = "rs";
        cfg.client_secret = "the resource server's secret";
        cfg.endpoints.introspection = string(c.fix().address + "/introspect");
        cfg.http = holders_http(c);
        net::oidc::bearer_auth::options o;
        o.introspection_cache = std::chrono::minutes(1);
        net::oidc::bearer_auth auth(cfg, o);
        net::http::server s;
        s.use(auth);
        s.route("/", [](net::http::request, net::http::response_writer w) { w.write("in"); });
        auto req = net::http::test_request("GET", "/api");
        req.set_header("Authorization", "Bearer opaque");
        net::http::response_recorder rec;
        rec.serve(s, req);
        ASSERT_EQ(rec.status(), 200);
        c.keep(auth);
    }

    void net_oauth2_token_source(drop::ctx& c) {
        net::oauth2::config cfg;
        cfg.client_id = "web";
        cfg.client_secret = "a client secret";
        cfg.endpoints.token = string(c.fix().address + "/token");
        cfg.http = holders_http(c);
        auto source = cfg.source();
        auto t = source.token();
        ASSERT_TRUE(t) << t.error().message();
        c.keep(source);
    }

    // ---- s3 ----
    // The store's lifecycle task holds the store weakly and sees it gone at
    // its next tick (lifecycle_interval, an hour by default; its frame and
    // its tick's timer stay until then): the s3::server row's store ticks
    // every 200 ms, so that what is left after a tick is what counts. The
    // fixture's store keeps the default: its ticks would churn select
    // waiters in the middle of the client rows' counts
    net::s3::server s3_store(duration lifecycle = std::chrono::hours(1)) {
        net::s3::server_options so;
        so.keys.push_back({"demo", "demo-secret", {}, true});
        so.lifecycle_interval = lifecycle;
        return net::s3::server(net::s3::storage::memory(), so);
    }

    void net_s3_server(drop::ctx& c) {
        c.keep(s3_store(std::chrono::milliseconds(200)));
    }

    // A store of the case's (its lifecycle tick at 200 ms, as the
    // s3::server row's), its events() taken and one event queued (a bucket
    // made through a test server of the case's), the channel dropped unread
    void net_s3_server_events(drop::ctx& c) {
        net::s3::server store = s3_store(std::chrono::milliseconds(200));   // the s3::server row's tick
        async::receive_channel<net::s3::event> events = store.events();
        net::http::test_server srv{store.handler()};
        net::http::client web;
        web.idle_timeout = std::chrono::milliseconds(300);
        web.connect_timeout = std::chrono::seconds(1);   // net_http_client's note
        net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}, .http = web});
        ASSERT_TRUE(s3.create_bucket("events"));
        srv.close();
        c.keep(store);
        c.keep(events);
    }

    void net_s3_setup(drop::fixture& f) {
        auto store = s3_store();
        auto& srv = f.own<net::http::test_server>(store.handler());
        f.hold(store);
        f.address = std::string(srv.url().as_string_view());
        net::s3::client s3(string(f.address), {.credentials = {"demo", "demo-secret"}});
        (void)s3.create_bucket("photos");
        (void)s3.put("photos", "a.txt", string(std::string(1 << 20, 'a')));
    }

    // ---- sasl: SCRAM exchanges let go of mid-exchange, holding their secret ----
    // A client past first(): its prepared password held in its state until
    // final() or close() (sgcl/net/sasl.h), dropped with neither
    void net_sasl_scram_client(drop::ctx& c) {
        net::sasl::scram_client client(net::sasl::scram_hash::sha256, "user", "pencil");
        ASSERT_FALSE(client.first().empty());
        c.keep(client);
    }

    // A server past first(): the user's StoredKey and ServerKey held from
    // first() to final() (sgcl/net/sasl.h), dropped with neither final()
    // nor close(); its lookup, a callable of the program's, holds the
    // program's object back in the cycle case
    void net_sasl_scram_server(drop::ctx& c) {
        const auto creds = net::sasl::scram_credentials::derive("pencil");
        net::sasl::scram_server server(net::sasl::scram_hash::sha256,
                                       [creds, back = c.back()](const string&) -> optional<net::sasl::scram_credentials> {
                                           (void)back;
                                           return creds;
                                       });
        net::sasl::scram_client client(net::sasl::scram_hash::sha256, "user", "pencil");
        auto server_first = server.first(client.first());
        client.close();
        ASSERT_TRUE(server_first) << server_first.error().message();
        c.keep(server);
    }

    // A client whose http client lets an idle connection go after 300 ms
    // and a won dial's timer after 1 s (its pool's timer record and the
    // dial's timer stay until then: net_http_client's note)
    net::s3::client s3_client(drop::ctx& c) {
        net::http::client web;
        web.idle_timeout = std::chrono::milliseconds(300);
        web.connect_timeout = std::chrono::seconds(1);
        return net::s3::client(string(c.fix().address), {.credentials = {"demo", "demo-secret"}, .http = web});
    }

    void net_s3_client(drop::ctx& c) {
        net::s3::client s3 = s3_client(c);
        ASSERT_TRUE(s3.bucket_exists("photos"));
        c.keep(s3);
    }

    // An object whose body (1 MiB) is not read
    void net_s3_object(drop::ctx& c) {
        net::s3::client s3 = s3_client(c);
        auto o = s3.get("photos", "a.txt");
        ASSERT_TRUE(o) << o.error().message();
        c.keep(s3);
        c.keep(*o);
    }

    // ---- webdav ----
    void net_webdav_server(drop::ctx& c) {
        net::webdav::server dav{string_view(c.fix().dir)};
        c.keep(dav);
    }

    // ---- keys whose close() zeroes them ----
    void net_dkim_signer(drop::ctx& c) {
        auto pem = io::read_file(string(drop_makers::testdata("ed25519.key")));
        ASSERT_TRUE(pem);
        auto s = net::dkim::signer::from_pem("example.com", "sel", pem->as_span());
        ASSERT_TRUE(s) << s.error().message();
        c.keep(*s);
    }

    void net_tls_identity(drop::ctx& c) {
        c.keep(test_identity());
    }

    void net_tls_ticket_keys(drop::ctx& c) {
        c.keep(net::tls::ticket_keys());
    }

    void net_tls_ech_key(drop::ctx& c) {
        c.keep(net::tls::ech_key::generate("public.example"));
    }
}
