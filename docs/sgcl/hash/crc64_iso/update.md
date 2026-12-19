[sgcl](../../README.md) › [hash](../README.md) › [crc64_iso](README.md)

# sgcl::hash::crc64_iso::update

```cpp
void update(span<const byte> data) noexcept;
```

Hashes `data` after the bytes hashed before: the CRC goes on over them. The span takes the forms bytes come in — a
`vector<byte>`, a `std::vector<std::byte>`, the bytes a read of io filled, a part of any of them — as a `span<const
byte>` takes them; an array of `uint8_t` through `std::as_bytes`. A text, the digest of another hasher and a span of
bytes the caller may write go in through the overloads of [mixin::hasher::update](../mixin/hasher/update.md), which
hand their bytes to this one.

It never fails: Go's `h.Write(p)`, whose error is always nil.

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
#include <sgcl/core.h>
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> data(1000);
    for (int i : range(1000)) {
        data[i] = byte(i);
    }
    hash::crc64_iso h;
    for (int i : range(10)) {
        h.update(data.as_slice(i * 100, 100));
    }
    println("{}", h.value() == hash::crc64_iso::of(data));
    println("{:016x}", h.value());
}
```

Output:

```text
true
6bbe8e32a96d42c0
```

## See also

- [mixin::hasher::update](../mixin/hasher/update.md): a text, a digest, a std::span of bytes
- [of](../mixin/hasher/of.md): the same in one call
- [sgcl::hash::crc64_iso](README.md)
