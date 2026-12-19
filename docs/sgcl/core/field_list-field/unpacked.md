[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::unpacked

```cpp
field& unpacked() noexcept;
```

[protobuf](../../encoding/protobuf/README.md): a repeated number written as a field per element, as proto2 writes it, rather than
packed in one field of their bytes (proto3's form, the default). A reader takes either form whatever the option says.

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

struct series {
    vector<int32_t> packed;
    vector<int32_t> loose;

    void describe(field_list& f) {
        f.add("packed", packed).number(1);
        f.add("loose", loose).number(2).unpacked();
    }
};

int main() {
    println(encoding::hex::encode(encoding::protobuf::encode(series{{1, 2}, {1, 2}})));
}
```

Output:

```text
0a02010210011002
```

## See also

- [protobuf](../../encoding/protobuf/README.md)
- [sgcl::field_list::field](README.md)
