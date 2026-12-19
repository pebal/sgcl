[sgcl](../../../README.md) › [net](../../README.md) › [ldap](../README.md) › [client](README.md)

# sgcl::net::ldap::client::bind_external, async_bind_external

```cpp
expected<void, io::error> bind_external(const string& authz = {}) const;                // (1)
async::task<expected<void, io::error>> async_bind_external(string authz = {}) const;    // (2)
```

A SASL bind of EXTERNAL (RFC 4422 Appendix A): the identity the transport proves — the client certificate of
TLS ([tls::config](../../tls/config.md)), the peer of a unix socket — or the one asked for in its name. A session
with no such identity is refused.

`bind_external` waits on the calling thread; a task awaits `async_bind_external`.

## Parameters

| Parameter | Description |
|---|---|
| `authz` | the authorization identity to act as; empty: the one the transport gives |

## Return value

Nothing; the server's refusal as its code (`errc::inappropriate_authentication`, `errc::auth_method_not_supported`).
`errc::malformed` where the server sends an entry, a reference or an intermediate response under the operation's id
(RFC 4511 answers it by one message alone): that ends the session, nothing of it kept, and the client's later calls
answer the same error. `ETIMEDOUT` past the options' timeout, which ends the session too (Notes).

## Complexity

A round trip.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Notes

A bind that reaches the options' timeout before its BindResponse sends nothing more and ends the session: RFC 4511
lets no message follow a BindRequest before its response (§4.2.1) and no bind be abandoned (§4.11), and the client
cannot know whether the server took the bind, so what the session acts as is unknown. Every later call on the client
answers the same error; a program that wants to go on [connects](connect.md) again and binds. Every other operation
abandons itself at its timeout and the session goes on ([the rules](../README.md#the-rules), 5).

A bind started while other operations are in flight waits until each of them has its answer or reaches its timeout,
and is then the next request sent; its timeout counts from the call, so a bind behind a long search may reach it
before anything of it is sent, which ends the session as above. From a bind's call to its response, every call
started meanwhile waits for that response before anything of it is sent (RFC 4511 §4.2.1), but two:
[start_tls](start_tls.md) is refused, and an [unbind](unbind.md) is the session's last request: it waits for the
bind's response where the bind has been sent, never for a bind still waiting for its turn, and the calls held then,
such a bind among them, answer `io::errc::closed`, nothing of them sent. Where an operation reaches its timeout
while a bind waits, its AbandonRequest follows the bind's response if the bind has been sent or is next; while the
bind still waits for another operation, the AbandonRequest goes at once and the bind follows it. Whether the server
takes the bind or refuses it, the session goes on, and the calls held behind the bind then have their turns.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ldap.h>

using namespace sgcl;

int main() {
    net::ldap::client::options o;
    o.security = net::ldap::security::none;  // slapd on this machine, no TLS
    net::ldap::client c = net::ldap::client::connect("ldap://localhost:3890", o).value();
    auto r = c.bind_external();  // TCP without a client certificate: nothing to prove
    println("{}", bool(r));
}
```

Output:

```text
false
```

## See also

- [bind](bind.md)
- [start_tls](start_tls.md)
- [client](README.md)
