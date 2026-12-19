[sgcl](../../README.md) › [crypto](../README.md) › [mldsa65](../mldsa.md) › [public_key](README.md)

# sgcl::crypto::mldsa65::public_key::verify

```cpp
[[nodiscard]] bool verify(span<const byte> message, span<const byte> signature) const noexcept;    // (1)
[[nodiscard]] bool verify(span<const byte> message, span<const byte> signature,                    // (2)
                          const options& o) const noexcept;
```

Whether `signature` is the key's signature of `message` under the context of `o` (ML-DSA.Verify, FIPS 204 Algorithm 3), hedged or deterministic alike. A signature of another length, a context over 255 bytes, hints that do not decode (indices not increasing, counts past ω, padding not zero) and a response over its bound are `false`, as is any that does not verify.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the message: bytes (a text through `as_span()`) |
| `signature` | the signature |
| `o` | the context the signature was made under ([options](../mldsa65-options.md)); `deterministic` is not read |

## Return value

`true` when the signature verifies.

## Complexity

Linear in the length of the message; the matrix is the key's, made once.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::mldsa65::private_key::generate();
    auto pub = key.public_key();
    auto sig = key.sign(string("hello").as_span());
    println("{} {}", pub.verify(string("hello").as_span(), sig),
            pub.verify(string("hellO").as_span(), sig));
}
```

Output:

```text
true false
```

## See also

- [private_key::sign](../mldsa65-private_key/sign.md)
- [sgcl::crypto::mldsa65::public_key](README.md)
