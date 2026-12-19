[sgcl](../../README.md) › [compress](../README.md) › [zstd](../zstd/README.md) › [dictionary](README.md)

# sgcl::compress::zstd::dictionary::bytes

```cpp
vector<byte> bytes() const noexcept;
```

The dictionary's bytes: those it was [parsed](parse.md) from, or those [train](train.md) made, zstd's format (or the
raw content a dictionary of other bytes is). What a program keeps in a file to read again with [parse](parse.md), and
what `zstd -D` takes. None for no dictionary.

## Parameters

None.

## Return value

The bytes, a new `vector<byte>`; empty for no dictionary.

## Complexity

Linear in the dictionary's size.

## Exceptions

None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    compress::zstd::dictionary words(slice<const byte>(string("level=info msg=\"request served\"")));
    auto kept = words.bytes();
    auto again = compress::zstd::dictionary::parse(kept);
    println("{} {}", kept.size(), again->size());
    println("{}", compress::zstd::dictionary().bytes().empty());
}
```

Output:

```text
31 31
true
```

## See also

- [parse](parse.md): the bytes read back
- [train](train.md): a dictionary made from samples
- [sgcl::compress::zstd::dictionary](README.md)
