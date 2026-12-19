[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_client](README.md)

# sgcl::net::sasl::scram_client::verify

```cpp
expected<void, io::error> verify(string_view server_final);
```

The server-final message checked: its signature (`v=`) must be HMAC(ServerKey, AuthMessage), which only a server
that holds the user's keys makes, so that the client knows it reached the server that has its password and not a
man in the middle. Compared in constant time.

## Parameters

| Parameter | Description |
|---|---|
| `server_final` | the server-final message |

## Return value

Nothing when the signature is the one. Or `net::errc::sasl_failed`: an `e=` (the server's reason in the message), no `v`, a signature that is not the one, a call out of its turn. `io::errc::closed` after [close](close.md).

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    net::sasl::scram_client::options o;
    o.nonce = "rOprNGfwEbeRWgbNEkqO";
    net::sasl::scram_client c(net::sasl::scram_hash::sha256, "user", "pencil", o);
    c.final("r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,"
            "s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096");
    println("{}", c.verify("v=AAAATRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4=").error().message());
}
```

Output:

```text
SCRAM the server's signature does not verify: it does not know the password: SASL authentication failed
```

## See also

- [final](final.md)
- [verified](verified.md)
- [scram_client](README.md)
