[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::fixed

```cpp
field& fixed() noexcept;
```

[protobuf](../../encoding/protobuf/README.md): an integer written in four or eight bytes, by its member's size, as protobuf's
`fixed32` and `fixed64` (unsigned) or `sfixed32` and `sfixed64` (signed), cheaper than a varint for values that are
mostly large (hashes, identifiers); an enum is written as a varint whatever it says, as protobuf has no fixed enum.
It reaches the elements of a container. A map's key and value take
[key_fixed](key_fixed.md) and [value_fixed](value_fixed.md); the fixed of a map field is not used.

## Parameters

None.

## Return value

This field, for the next option.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct ids {
    uint64_t hash = 0;
    int32_t offset = 0;

    void describe(field_list& f) {
        f.add("hash", hash).number(1).fixed();
        f.add("offset", offset).number(2).fixed();
    }
};

int main() {
    println(encoding::hex::encode(encoding::protobuf::encode(ids{0x1122334455667788, -2})));
}
```

Output:

```text
09887766554433221115feffffff
```

## See also

- [zigzag](zigzag.md)
- [key_fixed](key_fixed.md), [value_fixed](value_fixed.md): a map's key and value
- [protobuf](../../encoding/protobuf/README.md)
- [sgcl::field_list::field](README.md)
