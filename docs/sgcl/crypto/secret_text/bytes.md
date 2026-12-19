[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::secret_text::bytes

```cpp
const secret_bytes& bytes() const noexcept;
```

Returns the `secret_bytes` the text lies in, to read: where a `secret_bytes` is wanted, a copy by name for a field
of options (`.psk = text.bytes().clone()`), or wherever the module reads bytes, as the `span<const byte>` a
`secret_bytes` converts to by itself — [argon2::derive](../argon2/derive.md), [pbkdf2::derive](../pbkdf2/derive.md),
[hkdf::derive](../hkdf/derive.md), an HMAC's key, [age::encrypt_with_passphrase](../age-encrypt_with_passphrase.md). Nothing is copied; the reference lives as long as the
secret. The secret is not changed through it; to take the storage over, [into_bytes](into_bytes.md).

## Parameters

None.

## Return value

The secret's `secret_bytes`, of [size](size.md) bytes.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_text password = "correct horse battery staple";
    crypto::secret_bytes key =
        crypto::pbkdf2<crypto::sha256>::derive(password.bytes(), string("salt").as_span(), 1000,
                                               32);
    println("{} {}", key.size(), password.bytes().size() == password.size());
}
```

Output:

```text
32 true
```

## See also

- [into_bytes](into_bytes.md): the storage handed over
- [as_span](as_span.md): the same bytes, as a span
- [secret_bytes](../secret_bytes/README.md)
- [sgcl::crypto::secret_text](README.md)
