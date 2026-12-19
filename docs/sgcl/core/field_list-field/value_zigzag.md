[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::value_zigzag

```cpp
field& value_zigzag() noexcept;
```

[protobuf](../../encoding/protobuf/README.md): the value of a map written as protobuf's `sint32` or `sint64`, its sign folded
into the low bit, as protoc writes `map<K, sint32>`: a map's entry is a message of its own, whose value's encoding is
not the map field's. `tools/sgcl_protoc.py` writes it for a map whose value is a `sint32` or a `sint64`.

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

struct deltas {
    map<string, int32_t> plain;
    map<string, int32_t> folded;

    void describe(field_list& f) {
        f.add("plain", plain).number(1);
        f.add("folded", folded).number(2).value_zigzag();
    }
};

int main() {
    deltas d;
    d.plain["a"] = -1;
    d.folded["a"] = -1;
    println(encoding::hex::encode(encoding::protobuf::encode(d)));
}
```

Output:

```text
0a0e0a016110ffffffffffffffffff0112050a01611001
```

## See also

- [key_zigzag](key_zigzag.md): the key's
- [value_fixed](value_fixed.md)
- [zigzag](zigzag.md)
- [protobuf](../../encoding/protobuf/README.md)
- [sgcl::field_list::field](README.md)
