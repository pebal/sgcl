[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::zigzag

```cpp
field& zigzag() noexcept;
```

[protobuf](../../encoding/protobuf/README.md): an integer written as protobuf's `sint32` or `sint64`, its sign folded into the
low bit (0, −1, 1, −2 as 0, 1, 2, 3), so that a small negative number takes one byte where an `int32` takes ten. It
reaches the elements of a container and the keys of a map. A map's key and value have options of their own,
[key_zigzag](key_zigzag.md) and [value_zigzag](value_zigzag.md); the zigzag of a map field is its key's, as
key_zigzag.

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

struct delta {
    int32_t plain = 0;
    int32_t folded = 0;

    void describe(field_list& f) {
        f.add("plain", plain).number(1);
        f.add("folded", folded).number(2).zigzag();
    }
};

int main() {
    println(encoding::hex::encode(encoding::protobuf::encode(delta{-1, -1})));
}
```

Output:

```text
08ffffffffffffffffff011001
```

## See also

- [fixed](fixed.md)
- [key_zigzag](key_zigzag.md), [value_zigzag](value_zigzag.md): a map's key and value
- [protobuf](../../encoding/protobuf/README.md)
- [sgcl::field_list::field](README.md)
