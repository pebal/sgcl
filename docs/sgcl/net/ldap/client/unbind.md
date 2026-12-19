[sgcl](../../../README.md) › [net](../../README.md) › [ldap](../README.md) › [client](README.md)

# sgcl::net::ldap::client::unbind, async_unbind

```cpp
expected<void, io::error> unbind() const;                       // (1)
async::task<expected<void, io::error>> async_unbind() const;    // (2)
```

UnbindRequest (RFC 4511 §4.3), then the connection closed: the end of the session. The UnbindRequest is the
session's last request: the operations still waiting fail, and every call held back then or made after it answers
`io::errc::closed`, nothing of it sent. It waits for the response of a [bind](bind.md) that has been sent (RFC 4511
§4.2.1) and for an AbandonRequest being written, never for a bind still waiting for its turn, which fails with the
calls held. Made while [start_tls](start_tls.md) runs, it is refused with `errc::operations_error` ("StartTLS in
progress") and sends nothing (RFC 4511 §4.14.1); [close](close.md) ends the session then.

`unbind` waits on the calling thread; a task awaits `async_unbind`.

## Parameters

None.

## Return value

Nothing; for a session ended already, at once, the error that ended it (`io::errc::closed` after an unbind or a
[close](close.md)); `errc::operations_error` during StartTLS.

## Complexity

Constant.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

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
    println("{}", bool(c.unbind()));
    println("{}", c.who_am_i().error().code() == io::errc::closed);
}
```

Output:

```text
true
true
```

## See also

- [close](close.md)
- [client](README.md)
