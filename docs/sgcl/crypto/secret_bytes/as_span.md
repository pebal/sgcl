[sgcl](../../README.md) › [crypto](../README.md) › [secret_bytes](README.md)

# sgcl::crypto::secret_bytes::as_span, operator span\<const byte\>, operator span\<byte\>

```cpp
span<const byte> as_span() const noexcept;     // (1)
span<byte> as_span() noexcept;                 // (2)
operator span<const byte>() const noexcept;    // (3)
operator span<byte>() & noexcept;              // (4)
```

Returns the bytes as a [span](../../core/aliases.md) over the secret's own memory, its inline bytes or its block,
valid until the secret is resized, moved from or destroyed. Nothing is copied. A secret is no owner of managed
memory, so it gives a view and never a [slice](../../core/slice/README.md): it converts to a span only, and a
function that keeps bytes gets a copy it makes itself.

1. The bytes to read.
2. The bytes to write: what [random::fill](../random/fill.md), a key derivation's `derive_to` or an AEAD's `open_to`
   writes into.
3. Implicit, so that a secret goes wherever the module takes bytes, as a [secret\<N\>](../secret/README.md) does.
4. Implicit too, for a secret the program may change, so that it goes wherever the module writes bytes:
   [random::fill](../random/fill.md), an AEAD's `open_to`, rsa's `decrypt_oaep_to`. Not for a `const` secret, nor
   for a temporary one, whose bytes, once written, no one would read.

## Parameters

None.

## Return value

A span of [size](size.md) bytes.

## Complexity

Constant.

## Exceptions

None.

## Notes

The span is the secret's own place; what the program copies out of it (into a `vector`, a string) is a copy the
secret does not clear. A `secret_bytes` has no `operator[]` of its own: a byte is reached through the span.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_bytes keys(64);
    crypto::random::fill(keys);  // taken as a span<byte>

    // two keys of one secret: the first half seals, the second is kept for later
    crypto::chacha20_poly1305 aead(keys.as_span().first(32));
    auto nonce = encoding::hex::decode("070000004041424344454647");
    auto sealed = aead.seal(nonce, string("attack at dawn").as_span());
    println("{} {}", aead.open(nonce, sealed).has_value(), keys.as_span().subspan(32).size());
}
```

Output:

```text
true 32
```

## See also

- [size](size.md): the number of bytes
- [sgcl::crypto::secret_bytes](README.md)
