[sgcl](../../README.md) › [net](../README.md) › [nats](README.md) › [client](client/README.md) › options

# sgcl::net::nats::client::options

```cpp
#include <sgcl/net/nats/client.h>   // or <sgcl/net/nats.h>

namespace sgcl::net::nats {
    class client {
    public:
        struct options {
            string user;
            crypto::secret_text password;
            crypto::secret_text token;
            crypto::secret_text nkey_seed;
            string jwt;
            string name;
            net::tls::config tls;
            duration ping_interval = std::chrono::minutes(2);
            int max_pings_out = 2;
            duration timeout = std::chrono::seconds(30);
            size_t queue = 65536;
            async::stop_token stop;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::nats::client::options` is how a [client](client/README.md) talks to its server, the argument of
[connect](client/connect.md).

`password`, `token` and `nkey_seed` are [crypto::secret_text](../../crypto/secret_text/README.md): a literal sets
them unchanged, in an assignment or a designated initializer, a `string` by name, `crypto::secret_text(s)`, and they
are read through `as_string_view()`. The client writes the password and the token straight into the CONNECT line, in
a buffer that zeroes itself, never into a JSON document, and zeroes them as soon as the line is made; the seed is
read for the server's nonce's signature alone and zeroed once it is signed. A URL's password, or a token given as its
user alone, is percent-decoded straight into a secret; the URL itself still holds it, as the program's own text
does, a managed text zeroed by nobody, whose bytes stay in the freed memory after it is collected until that memory
is used again, and each call of the URL's `password()` or `username()` makes another such copy, as the client's
reading of it does ([url::parse](../url/parse.md) zeroes its own working copies). A secret given here is left
nowhere.

## Member objects

| Member | Description |
|---|---|
| `user`, `password` | the login, the password a `crypto::secret_text`; empty: the URL's |
| `token` | an authorization token, a `crypto::secret_text`; empty: the URL's user when it has no password |
| `nkey_seed` | a user's nkey seed ("SU..."), a `crypto::secret_text`: the server's nonce signed with its Ed25519 key, the public key sent beside |
| `jwt` | a user JWT sent beside the nkey (decentralized authentication) |
| `name` | the connection's name the server shows |
| `tls` | the [tls::config](../tls/config.md) of `tls://` and of a server that requires TLS; the server's name the URL's host when none is set. Set up here, any field of it other than a default config's (`server_name`, `roots`, `identities`, `groups`, `ciphers`, `min_version`, `max_version`, `alpn`, `insecure_skip_verify`, `handshake_timeout`, `session_cache`, `session_tickets`, `revocation`, `revocation_timeout`, `crls`, `fetch_crls`, `revocation_cache`, the ECH fields, `key_log`, and the server's fields), TLS is required by the client (Go's `nats.Secure()`): a `nats://` server whose INFO offers neither `tls_required` nor `tls_available` fails the connect with `errc::server_error` before CONNECT, so the credentials are never sent in clear, and a server that offers TLS gets it even when it does not require it |
| `ping_interval` | how often a PING goes out; 2 minutes by default; zero: none |
| `max_pings_out` | the PINGs unanswered after which the connection is stale and ends; 2 by default |
| `timeout` | the dial, TLS and CONNECT together, then flush's wait and a write that has to wait for room in the socket's buffer, which ends within it (past it the connection ends with `ETIMEDOUT`); 30 s by default; zero: none |
| `queue` | the messages a subscription keeps until they are received; past it they are dropped; 65536 by default |
| `stop` | ends the dial with `ECANCELED` |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/nats.h>

using namespace sgcl;

int main() {
    net::nats::client::options o;
    o.name = "billing";
    o.ping_interval = std::chrono::seconds(30);
    net::nats::client nc = net::nats::client::connect("nats://localhost:4222", o).value();
    println("{}", bool(nc));
}
```

Output:

```text
true
```

## See also

- [connect](client/connect.md)
