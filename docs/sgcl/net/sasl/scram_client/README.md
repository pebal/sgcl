[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md)

# sgcl::net::sasl::scram_client

```cpp
#include <sgcl/net/sasl.h>

namespace sgcl::net::sasl {
    class scram_client {
    public:
        struct options;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`net::sasl::scram_client` is the client's side of one SCRAM exchange (RFC 5802): [first](first.md) the client-first
message, [final](final.md) the client-final message with the proof to the server's first, [verify](verify.md) the
server's signature checked — three steps a protocol carries in its own messages (IMAP's `AUTHENTICATE`, SMTP's and
POP3's `AUTH`, PostgreSQL's SASL messages). The password is used for the proof and zeroed when [final](final.md)
returns, whatever it answers, or at [close](close.md).

## Rules

- The steps in their order: a step out of its turn fails, and a failed step ends the exchange.
- An exchange is done when [verified](verified.md): a server that answered without its signature, or with another,
  is not trusted.
- [close](close.md) ends the exchange where the program leaves it (a protocol's error, an abort): the password zeroed
  at once, [final](final.md) and [verify](verify.md) answering `io::errc::closed` after it. An exchange let go of
  before final() without close() keeps the password until the collector's sweep of its state, which zeroes it.
- A handle of one word: a copy is the same exchange.

## Member types

| Type | Definition |
|---|---|
| [options](../scram_client-options.md) | the authzid, the channel's binding, the nonce |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](scram_client.md) | an exchange for a user and a password |
| `operator=` | the handle of another exchange |
| [mechanism](mechanism.md) | the mechanism's name |
| [first](first.md) | the client-first message |
| [final](final.md) | the client-final message to the server-first, a `crypto::secret_text` |
| [verify](verify.md) | the server-final checked |
| [verified](verified.md) | whether the server proved itself |
| [close](close.md) | ends the exchange: the password zeroed now |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    // RFC 5802 §5's exchange, SCRAM-SHA-1, its nonce fixed
    net::sasl::scram_client::options o;
    o.nonce = "fyko+d2lbbFgONRv9qkxdawL";
    net::sasl::scram_client c(net::sasl::scram_hash::sha1, "user", "pencil", o);
    println("{}", c.first());
    auto final_message = c.final("r=fyko+d2lbbFgONRv9qkxdawL3rfcNHYJY1ZVvWVs7j,"
                                 "s=QSXCR+Q6sek8bf92,i=4096");
    println("{}", final_message->as_string_view());
    println("{}", c.verify("v=rmF9pqV8S7suAoZWja4dJRkFsKQ=").has_value());
}
```

Output:

```text
n,,n=user,r=fyko+d2lbbFgONRv9qkxdawL
c=biws,r=fyko+d2lbbFgONRv9qkxdawL3rfcNHYJY1ZVvWVs7j,p=v0X8v3Bz2T0CJGbJQyF0X+HI4Ts=
true
```

## See also

- [scram_server](../scram_server/README.md)
- [sasl](../README.md)
