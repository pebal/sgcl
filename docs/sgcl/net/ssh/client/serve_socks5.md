[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [client](README.md)

# sgcl::net::ssh::client::serve_socks5, async_serve_socks5

```cpp
expected<void, io::error> serve_socks5(const string& address) const;                           // (1)
async::task<expected<void, io::error>> async_serve_socks5(string address) const;               // (2)
expected<void, io::error> serve_socks5(const net::listener& l) const;                          // (3)
async::task<expected<void, io::error>> async_serve_socks5(net::listener l) const;              // (4)
expected<void, io::error> serve_socks5(const net::listener& l,                                 // (5)
                                       const net::socks5::server& proxy) const;
async::task<expected<void, io::error>> async_serve_socks5(net::listener l,                     // (6)
                                                          net::socks5::server proxy) const;
```

Dynamic forwarding, `ssh -D` (OpenSSH's `DynamicForward`): a SOCKS5 proxy here whose connections the server makes,
each CONNECT a direct-tcpip channel (RFC 4254 §7.2) to its target, the name resolved by the server. It serves until
this SSH connection ends (then nothing for its close, its error otherwise) or the listener is closed
(`net::errc::server_closed`). BIND and UDP ASSOCIATE are refused: SSH has no way for them.

- (1–2) Listens on the address ("127.0.0.1:1080").
- (3–4) A listener the program made.
- (5–6) A listener and a [socks5::server](../../socks5-server/README.md) whose authentication, rules, timeouts and
  limits are taken as given (its `dial` is this connection's).

Who is served:

- (1–4) This machine's clients alone, judged per client, never per listener. A client with an address, a TCP peer's
  or the source a [PROXY header](../../proxy_protocol/README.md) gives, is served when it lies in the loopback
  networks (127.0.0.0/8 and ::1, the default server's `clients`), also where the address listened on is wider:
  `":1080"` listens on every interface, and a client from another host that reaches it is closed at once, nothing
  relayed for it; so is a client a balancer forwards through a PROXY listener, over TCP or a Unix socket, from
  anywhere but the loopback. A client without an address is served when its connection is a Unix socket's own: a
  Unix socket is reached from this machine alone, its access the socket file's permissions. A PROXY header that gives
  no address (`LOCAL`, `UNKNOWN`, a v2 family other than IPv4 and IPv6) leaves the connection's own: over TCP the
  peer's, the balancer's, judged as any TCP client's (a balancer on the loopback that sends one has that client
  served as its own); over a Unix socket none, and the client is closed, since a balancer may send such a header for
  a client of any host and only a Unix socket's client without a header is taken as this machine's. The default
  server never sets `allow_anonymous`. The proxy is this machine's, as
  OpenSSH's `-D` with a port alone binds the loopback.
- (5–6) As the server given says: a gateway for other hosts passes a server with its `authenticate` or `clients` set
  (the second program below); a Unix socket's clients have no address, so only `authenticate` or `allow_anonymous`
  serves them; a server with none of the three refuses every client.

The default server of (1–4) has no share of one address (`max_connections_per_address` zero), since every client of
a local proxy comes from the same address, 127.0.0.1; it serves at most 1000 clients at once, its `max_connections`.
A program needing another bound passes a server with the fields set, which (5–6) use as they are, its share of one
address included.

`serve_socks5` waits on the calling thread; a task awaits `async_serve_socks5`.

## Parameters

| Parameter | Description |
|---|---|
| `address` | where the proxy listens |
| `l` | a listener |
| `proxy` | the proxy's settings |

## Return value

Nothing at the SSH connection's close; its error; `net::errc::server_closed` for the listener's close.

## Complexity

Linear in the connections forwarded.

## Exceptions

- (1–6) `std::logic_error` when the handle is empty (default-constructed); (2), (4) and (6) throw it at the call,
  before a task is made.
- (3–6) `std::logic_error` when `l` is empty (default-constructed), at the call: (4) and (6) before a task is made.
- (1), (3), (5) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    // a server of the program's own that makes direct-tcpip connections
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return user == "me" && password == "pw";
    };
    srv.allow_direct_tcpip = [](const string&, const string&, uint16_t) { return true; };
    net::listener sl = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(sl));
    net::listener target = net::tcp::listen("127.0.0.1:0");
    auto echoing = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (c) {
            co_await c->async_copy_to(*c);
            if (auto done = co_await c->async_close(); !done) println("{}", done.error().message());
        }
    }(target));
    net::ssh::client::options o;
    o.user = "me";
    o.password = "pw";
    o.insecure_ignore_host_key = true;  // the example's own server
    net::ssh::client c = net::ssh::client::connect(sl.local_endpoint().to_string(), o).value();
    net::listener proxy = net::tcp::listen("127.0.0.1:0");
    auto forwarding = async::spawn(c.async_serve_socks5(proxy));
    net::connection through = net::socks5::connect(proxy.local_endpoint().to_string(),
                                                   target.local_endpoint().to_string()).value();
    through.write("over ssh -D");
    through.close_write();
    println("{}", through.read_all_text().value());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    println("{}", bool(forwarding.wait()));
    srv.close();
    serving.wait();
}
```

Output:

```text
over ssh -D
true
```

A gateway for other hosts by (6): the program's server asks each client for a username and a password (RFC 1929),
so the proxy may listen beyond the loopback; here it listens on the loopback, as the checker runs it.

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return user == "me" && password == "pw";
    };
    srv.allow_direct_tcpip = [](const string&, const string&, uint16_t) { return true; };
    net::listener sl = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(sl));
    net::listener target = net::tcp::listen("127.0.0.1:0");
    auto echoing = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (c) {
            co_await c->async_copy_to(*c);
            if (auto done = co_await c->async_close(); !done) println("{}", done.error().message());
        }
    }(target));
    net::ssh::client::options o;
    o.user = "me";
    o.password = "pw";
    o.insecure_ignore_host_key = true;  // the example's own server
    net::ssh::client c = net::ssh::client::connect(sl.local_endpoint().to_string(), o).value();
    net::socks5::server gateway;
    gateway.authenticate = [](const string& user, string_view password) {
        return user == "guest" && password == "letmein";
    };
    net::listener proxy = net::tcp::listen("127.0.0.1:0");  // a gateway's would be wider (":1080")
    auto forwarding = async::spawn(c.async_serve_socks5(proxy, gateway));
    const string at = proxy.local_endpoint().to_string();
    const string to = target.local_endpoint().to_string();
    println("without credentials: {}", net::socks5::connect(at, to).has_value());
    net::socks5::options credentials{.username = "guest", .password = "letmein"};
    net::connection guest = net::socks5::connect(at, to, credentials).value();
    guest.write("a guest's bytes");
    guest.close_write();
    println("{}", guest.read_all_text().value());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    println("{}", bool(forwarding.wait()));
    srv.close();
    serving.wait();
}
```

Output:

```text
without credentials: false
a guest's bytes
true
```

## See also

- [dial](dial.md)
- [socks5::server](../../socks5-server/README.md)
- [client](README.md)
