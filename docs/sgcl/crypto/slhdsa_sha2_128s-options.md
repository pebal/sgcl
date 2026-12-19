[sgcl](../README.md) › [crypto](README.md) › [slhdsa_sha2_128s](slhdsa.md)

# sgcl::crypto::slhdsa_sha2_128s::options

```cpp
#include <sgcl/crypto/slhdsa.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::slhdsa_sha2_128s {
    struct options {
        slice<const byte> context;
        bool deterministic = false;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::slhdsa_sha2_128s::options` is what a signature is made or checked with besides the message. One type serves the
twelve parameter sets: `options` of every `slhdsa_` namespace names it. Every field has a default:
`key.sign(m, {.context = string("app/v1")})`.

## Member objects

| Member | Description |
|---|---|
| `context` | the context string of FIPS 205 §10.2, at most 255 bytes, which binds a signature to its use: one made under a context verifies only under the same; empty, the default; bytes with their owner, as it is from a member of [family::bytes](../core/family/bytes.md) whose `as_slice()` is its own (a `string`, a `vector<byte>`), from one without (an `array<byte, N>`, an `inplace_vector<byte, N>`, a class with `as_span()` alone) through the copy spelled at the call, `slice<const byte>(a)`; a literal copied into a `string` first, `string("…")` |
| `deterministic` | [sign](slhdsa_sha2_128s-private_key/sign.md)'s: the randomness PK.seed (§10.2.1), so that one message gives one signature; `false`, the default, is hedged, n bytes of [crypto::random](random/README.md) a signature. [verify](slhdsa_sha2_128s-public_key/verify.md) does not read it |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::slhdsa_sha2_128s::private_key::generate();
    auto sig = key.sign(string("a message").as_span(), {.context = string("invoices")});
    auto pub = key.public_key();
    println("{} {}", pub.verify(string("a message").as_span(), sig,
                                {.context = string("invoices")}),
            pub.verify(string("a message").as_span(), sig, {.context = string("orders")}));
}
```

Output:

```text
true false
```

## See also

- [private_key::sign](slhdsa_sha2_128s-private_key/sign.md), [public_key::verify](slhdsa_sha2_128s-public_key/verify.md)
- [SLH-DSA](slhdsa.md)
