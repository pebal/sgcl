[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::number

```cpp
field& number(uint32_t n) noexcept;
```

The field's number: its key in [protobuf](../../encoding/protobuf/README.md)'s wire format, where no name travels, so that a field
may be renamed and a reader of an older or a newer version of the type still finds it. A number is from 1 to
536870911, each once in a type; protobuf writes no field without one. The formats that key by name (JSON, XML, CSV)
pass it over.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the number, 1 to 536870911 |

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

struct item {
    string sku;
    int32_t count = 0;

    void describe(field_list& f) {
        f.add("sku", sku).number(1);
        f.add("count", count).number(15);
    }
};

int main() {
    println(encoding::hex::encode(encoding::protobuf::encode(item{"x", 3})));
}
```

Output:

```text
0a01787803
```

## See also

- [protobuf](../../encoding/protobuf/README.md)
- [zigzag](zigzag.md), [fixed](fixed.md), [unpacked](unpacked.md), [oneof](oneof.md)
- [sgcl::field_list::field](README.md)
