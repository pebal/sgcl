[sgcl](../../../README.md) › [net](../../README.md) › [ldap](../README.md) › [client](README.md)

# sgcl::net::ldap::client::connect, async_connect

```cpp
static expected<client, io::error> connect(const string& url);                                          // (1)
static async::task<expected<client, io::error>> async_connect(string url) noexcept;                     // (2)
static expected<client, io::error> connect(const string& url, const options& o);                        // (3)
static async::task<expected<client, io::error>> async_connect(string url, options o) noexcept;          // (4)
static expected<client, io::error> connect(const net::connection& transport, const options& o);         // (5)
static async::task<expected<client, io::error>> async_connect(net::connection transport, options o);    // (6)
```

A session with an LDAP server: the connection; TLS from the first byte for `ldaps://`, port 636 or
`security::tls`; StartTLS when the security asks for it (`automatic` on `ldap://`, `starttls`), a refusal of it
the error; a simple bind when the URL has a user or a password. A session without them is anonymous until a
[bind](bind.md).

- (1–4) The server of the URL: `ldap://host[:port]`, `ldaps://host[:port]`, the scheme in any case (`LDAP://host`),
  or `host[:port]`; its user (a DN, percent-encoded where it needs to be) and password a simple bind's. A text with
  `://` is read as a URL, and any other scheme (`ldapi`, `http`) is `net::errc::unsupported_scheme`. In
  `host[:port]`, a text with an `@`, or a host with a byte up to 0x20 (a control byte, a space, a NUL), `/`, `?`, `#`
  or `\`, is `net::errc::invalid_address`. Each is refused before anything is dialed.
- (5–6) Over a connection the program made (a unix socket, a tunnel); TLS, StartTLS and no bind as the options
  say.

The options' timeout bounds the dial and TLS's handshake, then each operation's wait; their stop ends the dial
with `ECANCELED`.

## Parameters

| Parameter | Description |
|---|---|
| `url` | where the server is |
| `transport` | a connection to it |
| `o` | the security, TLS, the timeout, the stop |


## Return value

The session; the dial's error, TLS's, the refusal of StartTLS, `errc::invalid_credentials` for a bind refused,
`net::errc::invalid_url` for a URL that is not one (a host with a NUL among them), `net::errc::unsupported_scheme`
for a scheme neither `ldap` nor `ldaps`, `net::errc::invalid_address` for a `host[:port]` that is not one; these
three before anything is dialed. A StartTLS or a bind that reaches the timeout (`ETIMEDOUT`), or a StartTLS past its
bound of intermediate responses (`errc::limit_exceeded`), ends the session as [start_tls](start_tls.md) and
[bind](bind.md) say: no session is returned.

An error quotes the URL without its user and password. A URL that parses with a host loses exactly the user, the
password and the `@` its parse found, and where it had them the rest is shown as its `to_string()` writes it, so
`ldap://cn=admin:s3cret@host` reads `ldap://host`; an `@` of its path, query or fragment stays. A text that does not
parse, or parses without a host, loses everything from after the scheme's `://` (from its start without one) through
its last `@`, so there an `@` of a path or query takes the host with it. The error drops what the URL's form marks
as user information, nothing else: a URL mistyped so that its password parses as a path, `http://u://x:pw@host/`, is
shown whole, the password in it.

## Complexity

A round trip for each step: the dial, TLS, StartTLS, the bind.

## Exceptions

- (1), (3), (5) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (5–6) `std::logic_error` when `transport` is empty (default-constructed); (6) throws it at the call, before a task
  is made.
- (2), (4) None.

## Notes

A password given inside the URL stays in the program's URL, a managed text zeroed by nobody, whose bytes stay in the
freed memory after it is collected until that memory is used again, and each call of the URL's `password()` makes
another such copy, as the client's reading of it does ([url::parse](../../url/parse.md) zeroes its own working copies).
A password given to [bind](bind.md) is left nowhere: the bind request is encoded in wiping storage, written from there
and zeroed once written.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ldap.h>

using namespace sgcl;

int main() {
    net::ldap::client::options o;
    o.security = net::ldap::security::none;  // slapd on this machine, no TLS
    auto c = net::ldap::client::connect("ldap://cn=admin,dc=example,dc=com:secret@localhost:3890", o);
    println("{}", c->who_am_i().value());
    auto refused = net::ldap::client::connect("ldap://cn=admin,dc=example,dc=com:nope@localhost:3890", o);
    println("{}", refused.error().code() == net::ldap::errc::invalid_credentials);
}
```

Output:

```text
dn:cn=admin,dc=example,dc=com
true
```

## See also

- [options](../client-options.md)
- [bind](bind.md)
- [client](README.md)
