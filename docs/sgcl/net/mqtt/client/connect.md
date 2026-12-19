[sgcl](../../../README.md) › [net](../../README.md) › [mqtt](../README.md) › [client](README.md)

# sgcl::net::mqtt::client::connect, async_connect

```cpp
static expected<client, io::error> connect(const string& url);                                          // (1)
static async::task<expected<client, io::error>> async_connect(string url) noexcept;                     // (2)
static expected<client, io::error> connect(const string& url, const options& o);                        // (3)
static async::task<expected<client, io::error>> async_connect(string url, options o) noexcept;          // (4)
static expected<client, io::error> connect(const net::connection& transport, const options& o);         // (5)
static async::task<expected<client, io::error>> async_connect(net::connection transport, options o);    // (6)
```

A session with a broker: the connection, CONNECT with what the [options](../client-options.md) say (the client id,
the credentials, clean start and session expiry, keep alive, the will, the limits), CONNACK read and what it says
taken (an assigned client id, the broker's keep alive, its receive maximum, maximum QoS, retain, topic alias
maximum and maximum packet size, which later calls keep).

- (1–4) The broker of the URL: `mqtt://`, `mqtts://`, `ws://`, `wss://`. Its user and password go into CONNECT
  when the options have none; over a WebSocket the handshake's request names the scheme, the host and the URL's path
  and query, never the user and password.
- (5–6) Over a connection the program made (a tunnel, a pipe in memory).

## Parameters

| Parameter | Description |
|---|---|
| `url` | the broker's URL |
| `transport` | a connection to it |
| `o` | the options |

## Return value

The session; the dial's error, TLS's, the WebSocket handshake's; `errc::refused` for a CONNACK that refuses
(its reason code: 0x86 bad user name or password, 0x87 not authorized, 0x84 unsupported protocol version, ...);
`errc::packet_too_large` for a field past 65535 bytes (the client id, the user, the password, a field of the will),
nothing sent, and for a CONNACK larger than the options' `maximum_packet_size`; `net::errc::invalid_url` and
`unsupported_scheme` for a URL that is not one of these, a host with a NUL among them, never dialed.

An error quotes the URL without its user and password. A URL that parses with a host loses exactly the user, the
password and the `@` its parse found, and where it had them the rest is shown as its `to_string()` writes it, so
`mqtt://u:s3cret@host` reads `mqtt://host`; an `@` of its path, query or fragment stays. A text that does not parse,
or parses without a host, loses everything from after the scheme's `://` (from its start without one) through its
last `@`, so there an `@` of a path or query takes the host with it. The error drops what the URL's form marks as
user information, nothing else: a URL mistyped so that its password parses as a path, `http://u://x:pw@host/`, is
shown whole, the password in it.

## Complexity

One round trip after the connection.

## Exceptions

- (1), (3), (5) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (5–6) `std::logic_error` when `transport` is empty (default-constructed); (6) throws it at the call, before a task
  is made.
- (2), (4) None.

## Notes

A password given inside the URL stays in the program's URL, a managed text zeroed by nobody, whose bytes stay in the
freed memory after it is collected until that memory is used again, and each call of the URL's `password()` makes
another such copy, as the client's reading of it does ([url::parse](../../url/parse.md) zeroes its own working copies).
A password given in the [options](../client-options.md), a `crypto::secret_text`, is left nowhere: CONNECT is encoded in
wiping storage of its exact size and zeroed once sent, and over a WebSocket (`ws://`, `wss://`) the frame made of it
goes uncompressed, its copies zeroed once written ([how](../../http/websocket/README.md#rules)).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/mqtt.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::mqtt::broker b;
    b.allow_anonymous = true;  // every client: this program's own, on the loopback
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(b.async_serve(l));
    string url = string::concat("mqtt://", l.local_endpoint().to_string());
    net::mqtt::client::options o;
    o.client_id = "sensor-17";
    o.version = net::mqtt::version::v3_1_1;
    net::mqtt::client c = net::mqtt::client::connect(url, o).value();
    println("{} {}", c.client_id(), c.session_present());
    c.disconnect();
    b.close();
    serving.wait();
}
```

Output:

```text
sensor-17 false
```

## See also

- [options](../client-options.md)
- [client](README.md)
