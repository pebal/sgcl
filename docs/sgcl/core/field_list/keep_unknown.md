[sgcl](../../README.md) › [core](../README.md) › [field_list](README.md)

# sgcl::field_list::keep_unknown

```cpp
void keep_unknown(vector<byte>& raw) noexcept;
```

Where a format that can keep what the type does not know keeps it: [protobuf](../../encoding/protobuf/README.md) appends to `raw`
each field whose number no field of the type has, as its bytes, and writes them back after the known fields, so a
program that reads a message of a newer version and writes it again loses nothing. The formats that cannot keep it
(JSON, XML, CSV) pass it over.

## Parameters

| Parameter | Description |
|---|---|
| `raw` | a member of the type, the unknown fields' bytes |

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct old_person {
    string name;
    vector<byte> unknown;

    void describe(field_list& f) {
        f.add("name", name).number(1);
        f.keep_unknown(unknown);
    }
};

int main() {
    auto newer = encoding::hex::decode("0a03416c611007").value();
    auto p = encoding::protobuf::decode<old_person>(newer).value();
    println("{} {}", p.name, encoding::hex::encode(p.unknown));
    println(encoding::hex::encode(encoding::protobuf::encode(p)));
}
```

Output:

```text
Ala 1007
0a03416c611007
```

## See also

- [add](add.md)
- [sgcl::field_list](README.md)
