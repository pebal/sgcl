[sgcl](../../README.md) › [hash](../README.md) › [siphash](README.md)

# sgcl::hash::siphash::update

```cpp
void update(span<const byte> data) noexcept;
```

Hashes `data` after the bytes hashed before: the bytes go in as little-endian words, each through two rounds, and
the bytes of a word not yet complete wait for the next. The span takes the forms bytes come in — a `vector<byte>`, a
`std::vector<std::byte>`, the bytes a read of io filled, a part of any of them — as a `span<const byte>` takes them;
an array of `uint8_t` through `std::as_bytes`. A text, the digest of another hasher and a span of bytes the caller
may write go in through the overloads of [mixin::hasher::update](../mixin/hasher/update.md), which hand their bytes
to this one.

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
    array<byte, 16> key = {};
    vector<byte> data(1000);
    for (int i : range(1000)) {
        data[i] = byte(i);
    }
    hash::siphash h(key);
    for (int i : range(10)) {
        h.update(data.as_slice(i * 100, 100));
    }
    println("{}", h.value() == hash::siphash::of(data, key));
    println("{:016x}", h.value());
}
```

Output:

```text
true
b8ca2496e93aa513
```

## See also

- [mixin::hasher::update](../mixin/hasher/update.md): a text, a digest, a std::span of bytes
- [of](../mixin/hasher/of.md): the same in one call
- [sgcl::hash::siphash](README.md)
