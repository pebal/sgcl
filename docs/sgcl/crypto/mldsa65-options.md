[sgcl](../README.md) › [crypto](README.md) › [mldsa65](mldsa.md)

# sgcl::crypto::mldsa65::options

```cpp
#include <sgcl/crypto/mldsa.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::mldsa65 {
    struct options {
        slice<const byte> context;
        bool deterministic = false;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::mldsa65::options` is what a signature is made or checked with besides the message, Go's
`mldsa.Options` and the choice between `Sign` and `SignDeterministic`. One type serves the three parameter sets:
`mldsa44::options` and `mldsa87::options` name it too. Every field has a default:
`key.sign(m, {.context = string("app/v1")})`.

## Member objects

| Member | Description |
|---|---|
| `context` | the context string of FIPS 204 §5.2, at most 255 bytes, which binds a signature to its use: one made under a context verifies only under the same; empty, the default; bytes with their owner, as it is from a member of [family::bytes](../core/family/bytes.md) whose `as_slice()` is its own (a `string`, a `vector<byte>`), from one without (an `array<byte, N>`, an `inplace_vector<byte, N>`, a class with `as_span()` alone) through the copy spelled at the call, `slice<const byte>(a)`; a literal copied into a `string` first, `string("…")` |
| `deterministic` | [sign](mldsa65-private_key/sign.md)'s: the signing randomness all zeros, so that one message gives one signature (FIPS 204 §3.4); `false`, the default, is hedged, 32 bytes of [crypto::random](random/README.md) a signature. [verify](mldsa65-public_key/verify.md) does not read it |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::mldsa65::private_key::generate();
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

- [private_key::sign](mldsa65-private_key/sign.md), [public_key::verify](mldsa65-public_key/verify.md)
- [ML-DSA](mldsa.md)
