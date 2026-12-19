[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::secret_text::as_span

```cpp
span<const byte> as_span() const noexcept;
```

Returns the bytes of the text as a span over the secret's own memory, the same bytes [as_string_view](as_string_view.md)
views and valid as long: for a function that reads bytes, a `span<const byte>` parameter, or a byte looked at.
Nothing is copied, and a span is a view, never kept: it is how a password, a passphrase or a PIN held as text goes to
every function of the module that reads bytes ([argon2::derive](../argon2/derive.md),
[pbkdf2::derive](../pbkdf2/derive.md), an HMAC's key, a PKCS #11 login). [bytes](bytes.md) gives the same bytes as the
`secret_bytes` they lie in.

## Parameters

None.

## Return value

A span of [size](size.md) bytes.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

#include <cstddef>

using namespace sgcl;

int main() {
    crypto::secret_text password = "hunter2";
    span<const byte> raw = password.as_span();
    println("{} {}", raw.size(), std::to_integer<int>(raw[0]));
}
```

Output:

```text
7 104
```

## See also

- [as_string_view](as_string_view.md): the same bytes, as text
- [bytes](bytes.md): the `secret_bytes`
- [sgcl::crypto::secret_text](README.md)
