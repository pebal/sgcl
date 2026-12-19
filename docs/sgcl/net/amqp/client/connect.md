[sgcl](../../../README.md) › [net](../../README.md) › [amqp](../README.md) › [client](README.md)

# sgcl::net::amqp::client::connect, async_connect

```cpp
static expected<client, io::error> connect(const string& url);                                     // (1)
static async::task<expected<client, io::error>> async_connect(string url) noexcept;                // (2)
static expected<client, io::error> connect(const string& url, const options& o);                   // (3)
static async::task<expected<client, io::error>> async_connect(string url, options o) noexcept;     // (4)
static expected<client, io::error> connect(const net::connection& transport, const string& url,    // (5)
                                           const options& o);
static async::task<expected<client, io::error>> async_connect(net::connection transport,           // (6)
                                                              string url, options o);
```

A connection to the broker: the dial, TLS for `amqps://`, the protocol header, the login by PLAIN, the tuning of
channels, frame size and heartbeat (the lower of both sides' values), the vhost opened.

- (1–4) The broker of the URL: `amqp://user:password@host[:5672]/vhost` or `amqps://...[:5671]`; "/" when it has
  no vhost (the vhost percent-encoded: `%2F` is "/").
- (5–6) Over a connection the program made (a tunnel, a unix socket); the URL gives the credentials and the vhost.

The login is the [options](../client-options.md)' user and password where they have them, else the URL's, and
guest:guest when neither gives a user.

The options' timeout bounds the dial, TLS and the handshake together; their stop ends the dial with `ECANCELED`.

## Parameters

| Parameter | Description |
|---|---|
| `url` | where the broker is, the credentials, the vhost |
| `transport` | a connection to it |
| `o` | TLS, heartbeats, frame size, channels, the timeout, the stop |


## Return value

The connection; the dial's error, TLS's, `errc::access_refused` for credentials refused, `errc::not_allowed` for
a vhost the broker does not have, `errc::not_implemented` for a broker of another version of AMQP,
`net::errc::invalid_url` or `net::errc::unsupported_scheme` for a URL that is not one, `errc::syntax_error` for a
vhost past 255 bytes, `errc::frame_error` for a broker that asks a `frame_max` below 4096. A host with a NUL is
`net::errc::invalid_url`, never dialed.

An error quotes the URL without its user and password. A URL that parses with a host loses exactly the user, the
password and the `@` its parse found, and where it had them the rest is shown as its `to_string()` writes it, so
`amqp://u:s3cret@host/` reads `amqp://host/`; an `@` of its path, query or fragment stays. A text that does not
parse, or parses without a host, loses everything from after the scheme's `://` (from its start without one) through
its last `@`, so there an `@` of a path or query takes the host with it. The error drops what the URL's form marks
as user information, nothing else: a URL mistyped so that its password parses as a path, `http://u://x:pw@host/`, is
shown whole, the password in it.

## Complexity

A few round trips.

## Exceptions

- (1), (3), (5) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (5–6) `std::logic_error` when `transport` is empty (default-constructed); (6) throws it at the call, before a task
  is made.
- (2), (4) None.

## Notes

A password given inside the URL stays in the program's URL, a managed text zeroed by nobody, whose bytes stay in the
freed memory after it is collected until that memory is used again, and each call of the URL's `password()` makes
another such copy, as the client's reading of it does ([url::parse](../../url/parse.md) zeroes its own working copies).
A password given in the options, a `crypto::secret_text`, is left nowhere: the login is built in wiping storage, written
from there and zeroed once written.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/amqp.h>

using namespace sgcl;

int main() {
    auto c = net::amqp::client::connect("amqp://guest:guest@localhost:5672/");
    println("{}", bool(c));
    auto refused = net::amqp::client::connect("amqp://guest:wrong@localhost:5672/");
    println("{}", refused.error().code() == net::amqp::errc::access_refused);
}
```

Output:

```text
true
true
```

## See also

- [options](../client-options.md)
- [open_channel](open_channel.md)
- [client](README.md)
