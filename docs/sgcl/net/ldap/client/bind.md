[sgcl](../../../README.md) › [net](../../README.md) › [ldap](../README.md) › [client](README.md)

# sgcl::net::ldap::client::bind, async_bind

```cpp
expected<void, io::error> bind(const string& dn, string_view password) const;                        // (1)
async::task<expected<void, io::error>> async_bind(string dn, crypto::secret_text password) const;    // (2)
```

A simple bind (RFC 4513 §5.1): the session acts as the DN from now on. Both empty is an anonymous bind; a DN
without a password is refused by the client with `errc::invalid_credentials`: a server takes such an
unauthenticated bind as anonymous (RFC 4513 §5.1.2), and a program that lost the password would go on unnoticed.
A password without a DN is refused the same way, never sent: some servers take it as anonymous too, and a program
whose DN came out empty would seem authenticated. A session may bind again as someone else. A DN made of a user's
text escapes it with [dn_escape](../dn_escape.md).

The password is read once, on entry: (1) takes any text as a view (a literal, a `string`) and copies it into a
[crypto::secret_text](../../../crypto/secret_text/README.md), the form (2) takes, a `string` by name,
`crypto::secret_text(s)`. The secret is read into the bind request and zeroed by the time the call returns.

`bind` waits on the calling thread; a task awaits `async_bind`.

## Parameters

| Parameter | Description |
|---|---|
| `dn` | the DN to act as: "cn=admin,dc=example,dc=com" |
| `password` | its password |

## Return value

Nothing; `errc::invalid_credentials` for a DN or a password refused, the server's other results as their codes.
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
    println("[{}]", c.who_am_i().value());
    c.bind("uid=alice,ou=people,dc=example,dc=com", "secret").value();
    println("{}", c.who_am_i().value());
    auto refused = c.bind("uid=alice,ou=people,dc=example,dc=com", "wrong");
    println("{}", refused.error().message());
}
```

Output:

```text
[]
dn:uid=alice,ou=people,dc=example,dc=com
ldap bind: invalid credentials
```

## See also

- [dn_escape](../dn_escape.md)
- [bind_plain](bind_plain.md)
- [bind_external](bind_external.md)
- [who_am_i](who_am_i.md)
- [client](README.md)
