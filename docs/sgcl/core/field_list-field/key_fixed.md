[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::key_fixed

```cpp
field& key_fixed() noexcept;
```

[protobuf](../../encoding/protobuf/README.md): the key of a map written in four or eight bytes, by its type's size, as
protobuf's `fixed32` and `fixed64` (unsigned) or `sfixed32` and `sfixed64` (signed), as protoc writes
`map<fixed32, V>`: a map's entry is a message of its own, whose key's encoding is not the map field's.
`tools/sgcl_protoc.py` writes it for a map whose key is a `fixed32`, `fixed64`, `sfixed32` or `sfixed64`.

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

struct labels {
    map<uint32_t, string> plain;
    map<uint32_t, string> fixed;

    void describe(field_list& f) {
        f.add("plain", plain).number(1);
        f.add("fixed", fixed).number(2).key_fixed();
    }
};

int main() {
    labels l;
    l.plain[7] = "x";
    l.fixed[7] = "x";
    println(encoding::hex::encode(encoding::protobuf::encode(l)));
}
```

Output:

```text
0a05080712017812080d07000000120178
```

## See also

- [value_fixed](value_fixed.md): the value's
- [key_zigzag](key_zigzag.md)
- [fixed](fixed.md)
- [protobuf](../../encoding/protobuf/README.md)
- [sgcl::field_list::field](README.md)
