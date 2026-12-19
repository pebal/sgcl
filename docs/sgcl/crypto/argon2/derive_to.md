[sgcl](../../README.md) › [crypto](../README.md) › [argon2](README.md)

# sgcl::crypto::argon2::derive_to

```cpp
static void derive_to(span<byte> out, span<const byte> password, span<const byte> salt);    // (1)
static void derive_to(span<byte> out, span<const byte> password, span<const byte> salt,
                      const options& o);                                                    // (2)
```

[derive](derive.md) into the program's own buffer: `out.size()` bytes, nothing allocated for the result. The
password, the salt and the optional inputs are hashed whole before the first byte of `out` is written, so `out` may
lie over any of them.

## Parameters

| Parameter | Description |
|---|---|
| `out` | where the key goes, at least 4 bytes: a `secret_bytes`, an `array`, the program's buffer |
| `password` | the password, bytes (a text through `as_span()`) |
| `salt` | the salt, at least 8 bytes |
| `o` | the variant, the costs, the secret and the associated data ([options](../argon2-options.md); (1) the defaults) |

## Return value

None.

## Complexity

As [derive](derive.md).

## Exceptions

`std::invalid_argument` when `out` is shorter than 4 bytes, and in every case [derive](derive.md) throws it; nothing
is written then.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <utility>

using namespace sgcl;

int main() {
    crypto::secret_bytes key(32);
    crypto::secret_bytes pepper(32);  // zeros here; a program reads its own
    crypto::argon2::derive_to(key, crypto::secret_text("password").as_span(),
                              string("somesalt").as_span(),
                              {.iterations = 1,
                               .memory = 8192,
                               .parallelism = 1,
                               .secret = std::move(pepper)});
    println(encoding::hex::encode(key));
}
```

Output:

```text
3561b238ebdd6105ad88c67fb50762397d1b5ae996a33b98ca47d58952a92d8e
```

## See also

- [derive](derive.md): the key as a new secret_bytes
- [sgcl::crypto::argon2](README.md)
