[sgcl](../../README.md) › [hash](../README.md) › [murmur3_128](README.md)

# sgcl::hash::murmur3_128::update

```cpp
void update(span<const byte> data) noexcept;
```

Hashes `data` after the bytes hashed before: the hasher mixes whole blocks of 16 bytes into its state and keeps the
rest until a block is whole, so that a hash in pieces is the hash in one call. The span takes the forms bytes come
in — a `vector<byte>`, a `std::vector<std::byte>`, the bytes a read of io filled, a part of any of them — as a
`span<const byte>` takes them; an array of `uint8_t` through `std::as_bytes`. A text, the digest of another hasher
and a span of bytes the caller may write go in through the overloads of
[mixin::hasher::update](../mixin/hasher/update.md), which hand their bytes to this one.

It never fails.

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
    hash::murmur3_128 h;
    for (int i : range(10)) {
        h.update(data.as_slice(i * 100, 100));
    }
    println("{}", h.value() == hash::murmur3_128::of(data));
}
```

Output:

```text
true
```

## See also

- [mixin::hasher::update](../mixin/hasher/update.md): a text, a digest, a std::span of bytes
- [of](../mixin/hasher/of.md): the same in one call
- [sgcl::hash::murmur3_128](README.md)
