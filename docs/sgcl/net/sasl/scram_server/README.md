[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md)

# sgcl::net::sasl::scram_server

```cpp
#include <sgcl/net/sasl.h>

namespace sgcl::net::sasl {
    class scram_server {
    public:
        struct options;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`net::sasl::scram_server` is the server's side of one SCRAM exchange: [first](first.md) the server-first message to
the client's first, [final](final.md) the server-final message once the client's proof is the user's. The user's
[credentials](../scram_credentials/README.md) come from the program's lookup: the server never sees the password.

## Rules

- The steps in their order: a step out of its turn fails, and a failed step ends the exchange.
- A user the lookup does not know is answered as one it knows, its proof never verifying.
- The user's keys lie in plain memory of the exchange's own, never managed, from [first](first.md), which moves them
  out of the credentials the lookup gave, to [final](final.md), which zeroes and drops them when it answers, the proof
  taken or refused. The servers of the module ([imap](../../imap/server/README.md),
  [pop3](../../pop3/server/README.md), [smtp](../../smtp/server/README.md)) drop them too where an exchange ends
  before final(): a client's `*`, a message that does not decode, the connection's end. An exchange a program leaves
  before final() keeps them there until the collection that finds it dead, which zeroes them, unless it ends the
  exchange by [close](close.md), which zeroes them at once. A lookup makes the
  credentials when it is asked rather than holding them in its closure, which is managed memory
  ([scram_credentials](../scram_credentials/README.md)).
- A handle of one word: a copy is the same exchange.

## Member types

| Type | Definition |
|---|---|
| [options](../scram_server-options.md) | the channel's data, whether -PLUS was offered, the nonce |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](scram_server.md) | an exchange with a lookup of the users' credentials |
| `operator=` | the handle of another exchange |
| [first](first.md) | the server-first message |
| [final](final.md) | the server-final message to a proof that is the user's |
| [user](user.md) | the user the client named |
| [authzid](authzid.md) | the identity it asked to act as |
| [authenticated](authenticated.md) | whether the proof was taken |
| [close](close.md) | ends the exchange: the user's keys zeroed now |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    // RFC 7677 §3 seen from the server, its nonce fixed
    vector<byte> salt = encoding::base64::standard.decode("W22ZaJ0SNY7soEsUEjb6gQ==").value();
    auto h = net::sasl::scram_hash::sha256;
    net::sasl::scram_server::options o;
    o.nonce = "%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0";
    net::sasl::scram_server srv(h, [salt, h](const string&) {
        // the keys made at each lookup, none held in the closure
        return optional(net::sasl::scram_credentials::derive("pencil", h, salt, 4096));
    }, o);
    println("{}", *srv.first("n,,n=user,r=rOprNGfwEbeRWgbNEkqO"));
    println("{}", *srv.final("c=biws,r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,"
                             "p=dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ="));
}
```

Output:

```text
r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096
v=6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4=
```

## See also

- [scram_client](../scram_client/README.md)
- [scram_credentials](../scram_credentials/README.md)
- [sasl](../README.md)
