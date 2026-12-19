[sgcl](../../../README.md) › [net](../../README.md) › [nats](../README.md) › [client](README.md)

# sgcl::net::nats::client::connect, async_connect

```cpp
static expected<client, io::error> connect(const string& url);                                          // (1)
static async::task<expected<client, io::error>> async_connect(string url) noexcept;                     // (2)
static expected<client, io::error> connect(const string& url, const options& o);                        // (3)
static async::task<expected<client, io::error>> async_connect(string url, options o) noexcept;          // (4)
static expected<client, io::error> connect(const net::connection& transport, const options& o);         // (5)
static async::task<expected<client, io::error>> async_connect(net::connection transport, options o);    // (6)
```

A connection to the server: the dial, its INFO, TLS for `tls://`, a server that requires it or options that set it
up, CONNECT with the credentials (the nonce signed with an nkey), and a PING whose PONG says the server took them.

- (1–4) The server of the URL: `nats://[user:password@]host[:4222]`, `nats://token@host`, `tls://host`, or
  `host:port`; the URL's credentials when the options have none.
- (5–6) Over a connection the program made.

The options' timeout bounds the dial, TLS and CONNECT together; their stop ends the dial with `ECANCELED`.

## Parameters

| Parameter | Description |
|---|---|
| `url` | where the server is, and the credentials |
| `transport` | a connection to it |
| `o` | the credentials, TLS, PINGs, the timeout, the queue of messages |


## Return value

The connection; the dial's error, TLS's, `errc::authorization_violation` for credentials refused, `errc::malformed`
for a peer that is no NATS server, `errc::server_error` for a server that offers no TLS when the options set it up,
`net::errc::invalid_url` or `net::errc::unsupported_scheme` for a URL that is not one, a host with a NUL among them,
never dialed.

An error quotes the URL without its user and password. A URL that parses with a host loses exactly the user, the
password and the `@` its parse found, and where it had them the rest is shown as its `to_string()` writes it, so
`nats://u:s3cret@host` reads `nats://host`; an `@` of its path, query or fragment stays. A text that does not parse,
or parses without a host, loses everything from after the scheme's `://` (from its start without one) through its
last `@`, so there an `@` of a path or query takes the host with it. The error drops what the URL's form marks as
user information, nothing else: a URL mistyped so that its password parses as a path, `http://u://x:pw@host/`, is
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
A password given in the [options](../client-options.md), a `crypto::secret_text`, is left nowhere: the CONNECT line is
built in a buffer that zeroes itself and the secret zeroed once the line is made.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/nats.h>

using namespace sgcl;

int main() {
    auto nc = net::nats::client::connect("nats://localhost:4222");
    println("{} {}", bool(nc), nc->server_id());
}
```

Output:

```text
true NTEST
```

## See also

- [options](../client-options.md)
- [client](README.md)
