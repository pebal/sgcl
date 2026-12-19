[sgcl](../../../README.md) › [net](../../README.md) › [ldap](../README.md) › [client](README.md)

# sgcl::net::ldap::client::bind_plain, async_bind_plain

```cpp
expected<void, io::error> bind_plain(const string& user, string_view password,                        // (1)
                                     const string& authz = {}) const;
async::task<expected<void, io::error>> async_bind_plain(string user, crypto::secret_text password,    // (2)
                                                        string authz = {}) const;
```

A SASL bind of PLAIN (RFC 4616): a user name as the server knows it (often not a DN: "alice", "u:alice") and its
password, and the identity to act as when it is another (authz, empty: the user's own). PLAIN sends the
password as it is: over TLS only, as the server usually demands. A server that does not offer PLAIN answers
`errc::auth_method_not_supported`.

The password is taken as [bind](bind.md)'s: (1) copies the view into a
[crypto::secret_text](../../../crypto/secret_text/README.md), the form (2) takes, a `string` by name,
`crypto::secret_text(s)`; the PLAIN message is made in storage that zeroes itself, and the secret is zeroed by the
time the call returns.

`bind_plain` waits on the calling thread; a task awaits `async_bind_plain`.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the authentication identity |
| `password` | its password |
| `authz` | the authorization identity to act as; empty: the user's own |

## Return value

Nothing; `errc::invalid_credentials` for credentials refused, `errc::auth_method_not_supported` where PLAIN is not
offered. `errc::malformed` where the server sends an entry, a reference or an intermediate response under the
operation's id (RFC 4511 answers it by one message alone): that ends the session, nothing of it kept, and the
client's later calls answer the same error. `ETIMEDOUT` past the options' timeout, which ends the session too
(Notes).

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
    auto r = c.bind_plain("alice", "secret");  // this slapd offers no PLAIN
    println("{}", r.error().code() == net::ldap::errc::auth_method_not_supported);
}
```

Output:

```text
true
```

## See also

- [bind](bind.md)
- [bind_external](bind_external.md)
- [client](README.md)
