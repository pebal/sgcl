[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::value_fixed

```cpp
field& value_fixed() noexcept;
```

[protobuf](../../encoding/protobuf/README.md): the value of a map written in four or eight bytes, by its type's size, as
protobuf's `fixed32` and `fixed64` (unsigned) or `sfixed32` and `sfixed64` (signed), as protoc writes
`map<K, fixed32>`: a map's entry is a message of its own, whose value's encoding is not the map field's.
`tools/sgcl_protoc.py` writes it for a map whose value is a `fixed32`, `fixed64`, `sfixed32` or `sfixed64`.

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

struct counts {
    map<string, uint32_t> plain;
    map<string, uint32_t> fixed;

    void describe(field_list& f) {
        f.add("plain", plain).number(1);
        f.add("fixed", fixed).number(2).value_fixed();
    }
};

int main() {
    counts c;
    c.plain["a"] = 7;
    c.fixed["a"] = 7;
    println(encoding::hex::encode(encoding::protobuf::encode(c)));
}
```

Output:

```text
0a050a0161100712080a01611507000000
```

## See also

- [key_fixed](key_fixed.md): the key's
- [value_zigzag](value_zigzag.md)
- [fixed](fixed.md)
- [protobuf](../../encoding/protobuf/README.md)
- [sgcl::field_list::field](README.md)
