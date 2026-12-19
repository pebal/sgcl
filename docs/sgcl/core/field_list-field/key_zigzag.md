[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::key_zigzag

```cpp
field& key_zigzag() noexcept;
```

[protobuf](../../encoding/protobuf/README.md): the key of a map written as protobuf's `sint32` or `sint64`, its sign folded into
the low bit, as protoc writes `map<sint32, V>`: a map's entry is a message of its own, whose key's encoding is not
the map field's. The [zigzag](zigzag.md) of a map field sets its key's too. `tools/sgcl_protoc.py` writes it
for a map whose key is a `sint32` or a `sint64`.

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

struct ranks {
    map<int32_t, string> plain;
    map<int32_t, string> folded;

    void describe(field_list& f) {
        f.add("plain", plain).number(1);
        f.add("folded", folded).number(2).key_zigzag();
    }
};

int main() {
    ranks r;
    r.plain[-1] = "x";
    r.folded[-1] = "x";
    println(encoding::hex::encode(encoding::protobuf::encode(r)));
}
```

Output:

```text
0a0e08ffffffffffffffffff0112017812050801120178
```

## See also

- [value_zigzag](value_zigzag.md): the value's
- [key_fixed](key_fixed.md)
- [zigzag](zigzag.md)
- [protobuf](../../encoding/protobuf/README.md)
- [sgcl::field_list::field](README.md)
