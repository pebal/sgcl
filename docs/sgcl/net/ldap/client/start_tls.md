[sgcl](../../../README.md) › [net](../../README.md) › [ldap](../README.md) › [client](README.md)

# sgcl::net::ldap::client::start_tls, async_start_tls

```cpp
expected<void, io::error> start_tls(const net::tls::config& c = {}) const;                // (1)
async::task<expected<void, io::error>> async_start_tls(net::tls::config c = {}) const;    // (2)
```

StartTLS (RFC 4511 §4.14): the session goes on over TLS from here, the server's name and certificate checked as the
config says (the URL's host when it names none). No other operation may be in flight, and none starts until it ends:
called while one is, a call held behind a [bind](bind.md) or a bind awaiting its response among them, it answers
`errc::operations_error` ("operations in flight") and sends nothing, and every other operation called once it has
checked, [unbind](unbind.md) among them, answers `errc::operations_error` ("StartTLS in progress"; a second
`start_tls`, "operations in flight"), nothing of it sent; [close](close.md) is the way to quit meanwhile.
[connect](connect.md) does it by itself for `security::automatic` and `starttls`; a session made with
`security::none` takes it here. A server that refuses leaves the session as it was, in clear text.

`start_tls` waits on the calling thread; a task awaits `async_start_tls`.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the roots, a client certificate, the server's name |

## Return value

Nothing; the server's refusal as its code, `errc::operations_error` while other operations are in flight, TLS's
error (which ends the session); `ETIMEDOUT` past the options' timeout and `errc::limit_exceeded` past 100 000
intermediate responses or 256 MiB of their messages, both of which end the session (Notes).

## Complexity

Two round trips and TLS's handshake.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Notes

StartTLS that reaches the options' timeout before its response, or is sent more than 100 000 intermediate responses
or 256 MiB of them, sends nothing more and ends the session: RFC 4511 lets no StartTLS be abandoned (§4.11) and no
message follow its request before its response (§4.14.1), and the server may already wait for TLS, so the
connection's layer is unknown. Every later call on the client answers the same error, so no later bind sends a
password in the clear; a program that wants to go on [connects](connect.md) again. `start_tls` takes no stop token:
its wait ends at its response, at the bound or at the timeout, and otherwise only with the session
([close](close.md) on another thread, the connection's end). The other extended operations ([extended](extended.md),
[who_am_i](who_am_i.md)) abandon themselves and the session goes on.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ldap.h>

using namespace sgcl;

int main() {
    net::ldap::client::options o;
    o.security = net::ldap::security::none;  // slapd on this machine, no TLS
    net::ldap::client c = net::ldap::client::connect("ldap://localhost:3890", o).value();
    c.bind("cn=admin,dc=example,dc=com", "secret").value();
    auto r = c.start_tls();  // this slapd has no TLS
    println("{} {}", bool(r), c.is_tls());
    println("{}", c.who_am_i().value());
}
```

Output:

```text
false false
dn:cn=admin,dc=example,dc=com
```

## See also

- [is_tls](is_tls.md)
- [security](../security.md)
- [client](README.md)
