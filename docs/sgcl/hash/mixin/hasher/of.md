[sgcl](../../../README.md) › [hash](../../README.md) › [mixin](../README.md) › [hasher](README.md)

# sgcl::hash::mixin::hasher\<D\>::of

```cpp
template<class... Args>
static auto of(span<const byte> data, const Args&... args) noexcept(/* see below */);    // (1)
template<class Data, class... Args>
static auto of(const Data& data, const Args&... args) noexcept(/* see below */);         // (2)
```

The hash of `data` in one call: `crc32::of(data)` is `crc32 h; h.update(data); return h.value();`, the value in the
type `value()` has, always as a value: a reference that `value()` returns is copied. A class whose `value()` returns a
C array, which no function returns by value, has `of` only for the arguments its own one-shot takes.

1. Bytes: a `span<const byte>` or anything one is made from, a `vector<byte>`, a slice of bytes, a
   `std::vector<std::byte>`, a [secret_bytes](../../../crypto/secret_bytes/README.md); an array of `uint8_t` through
   `std::as_bytes`.
2. The other forms [update](update.md) takes, each as it takes them: a text through its view — a
   [string](../../../core/string/README.md), a slice of characters, a `std::string`, a `std::string_view`, a literal,
   an array of `char`, a `char*` or a `const char*`, the last three up to their first NUL
   ([the rules](README.md#rules)) —, a digest, a `span<byte>`. Takes part only for those forms, and only where (1)
   takes `args`.

- (1–2) With arguments after the data, a seed or a key, for a class whose hash takes one and which declares a
  one-shot of its own ([the rules](README.md#rules)): `xxh3_64::of(data, seed)`, `xxh64::of(data, seed)`, `maphash::of(data, seed)`,
  `siphash::of(data, key)`. Such a class hashes in one call with no hasher made. Without arguments `of` exists only
  for a class made without them, so `siphash::of(data)` does not compile; and only such a class takes an argument,
  so a CRC does not go on from a value through `of`: `crc32::of(data, v)` does not compile, and
  [crc32::resume](../../crc32/resume.md) is what goes on from a value.

It is the only one-shot form: no free function per algorithm, as Go has `crc32.ChecksumIEEE` and
`adler32.Checksum`, and no template over the algorithm.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes or the text to hash |
| `args` | the seed or the key of the class, after the data |

## Return value

The hash: in the type of the class's own one-shot where it has one for `args`, else in the type of its `value()` —
`uint32_t`, `uint64_t` or `array<byte, 16>` — as a value, a reference copied (a C array, which no function returns
by value, is refused); the type is named at the call, where `D` is complete.

## Complexity

Linear in the size of `data`.

## Exceptions

None, but what the class's own one-shot throws: [crc](../../crc/README.md)'s `of(data, model)` throws
`std::invalid_argument` for a model out of its range. The call is `noexcept` where that one-shot is, and always
without arguments.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{:08x}", hash::crc32::of("123456789"));
    vector<byte> bytes = {byte('a'), byte('b'), byte('c')};
    println("{:08x} {:016x}", hash::adler32::of(bytes), hash::fnv64a::of(bytes));
    println("{}", encoding::hex::encode(hash::xxh3_128::of("abc")));

    // a seed or a key after the data
    println("{:016x}", hash::xxh3_64::of("abc", 42));
    array<byte, 16> key = {};
    println("{:016x}", hash::siphash::of("abc", key));
}
```

Output:

```text
cbf43926
024d0127 e71fa2190541574b
06b05ab6733a618578af5f94892f3950
d8438def21bbdcc3
3fc884964770eede
```

## See also

- [update](update.md): the same forms, in pieces
- [of_file](of_file.md): the hash of a whole file
- [sgcl::hash::mixin::hasher\<D\>](README.md)
