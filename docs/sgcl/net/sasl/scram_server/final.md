[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_server](README.md)

# sgcl::net::sasl::scram_server::final

```cpp
expected<string, io::error> final(string_view client_final);
```

The server-final message (`v=` and the server's signature) to the client's final message, when its proof is the
user's: the channel's binding (`c=`) the GS2 header and the channel's data the client named, the nonce the one of
[first](first.md), H(proof XOR HMAC(StoredKey, AuthMessage)) the StoredKey, compared in constant time. The user's
keys, which [first](first.md) kept in plain memory of the exchange's own, are zeroed and dropped when it answers,
whatever it answers; what it derives of them on the way (ClientSignature, ClientKey, the StoredKey of the proof) lies
in storage that zeroes itself, and so does the proof, decoded there from the message's base64 and zeroed when the
step returns.

## Parameters

| Parameter | Description |
|---|---|
| `client_final` | the client-final message |

## Return value

The message. Or `net::errc::sasl_failed` whose path is the server-final the protocol sends then: `e=invalid-proof`
(a proof that is not the user's, an unknown user), `e=channel-bindings-dont-match`, `e=other-error` (no `c`, `r` or
`p`, another nonce); or for a call out of its turn. `io::errc::closed` after [close](close.md).

## Complexity

Linear in the message.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    net::sasl::scram_server srv(net::sasl::scram_hash::sha256, [](const string& user) {
        // the keys made at each lookup, none held in the closure
        return user == "user" ? optional(net::sasl::scram_credentials::derive("pencil")) : nullopt;
    });
    net::sasl::scram_client wrong(net::sasl::scram_hash::sha256, "user", "eraser");
    auto first = srv.first(wrong.first());
    println("{}", srv.final(wrong.final(*first)->as_string_view()).error().path());
}
```

Output:

```text
e=invalid-proof
```

## See also

- [first](first.md)
- [authenticated](authenticated.md)
- [scram_server](README.md)
