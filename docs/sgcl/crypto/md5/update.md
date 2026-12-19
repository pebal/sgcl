[sgcl](../../README.md) › [crypto](../README.md) › [md5](README.md)

# sgcl::crypto::md5::update

```cpp
void update(span<const byte> data) noexcept;
```

Hashes the bytes of `data` in, after everything hashed before: a message fed in pieces of any length has the digest
of the whole. The span takes what bytes come in: a `vector<byte>`, an `array<byte, N>`, a `secret_bytes`, a slice of
them. A whole block is compressed at once, the rest waits in the hasher's buffer for the next call or for `value()`.

The text forms — a `string`, a text slice, a literal, a C string, a `std::string_view` — and a `span<byte>` are the
mixin's ([hash::mixin::hasher](../../hash/mixin/hasher/README.md)), each hashing the UTF-8 bytes where they lie.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to hash |

## Return value

None.

## Complexity

Linear in `data.size()`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 1321's example of 80 digits, fed in two pieces
    crypto::md5 h;
    h.update("1234567890123456789012345678901234567890");
    h.update("1234567890123456789012345678901234567890");
    println(encoding::hex::encode(h.value()));
}
```

Output:

```text
57edf4a22be3c955ac49da2e2107b67a
```

## See also

- [value](value.md): the digest of what was hashed in
- [hash::mixin::hasher](../../hash/mixin/hasher/README.md): the text forms, `copy_from` for a stream
- [sgcl::crypto::md5](README.md)
