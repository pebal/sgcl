[sgcl](../README.md) › [encoding](README.md) › [protobuf](protobuf/README.md)

# sgcl::encoding::protobuf::options

```cpp
#include <sgcl/encoding/protobuf.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class protobuf {
    public:
        struct options {
            uint32_t max_depth = 100;
            bool check_utf8 = true;
        };
    };
}
```

`sgcl::encoding::protobuf::options` is what a [decoding](protobuf/decode.md) accepts. A plain struct: set the fields
that differ.

## Member objects

| Object | Description |
|---|---|
| `max_depth` | messages nested inside one another, and groups skipped: `depth_limit` past it; 100, protobuf's own |
| `check_utf8` | a string field must hold UTF-8 (proto3's rule): `invalid_utf8` otherwise; `false` for proto2's messages, which have no such rule; `true` |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct note {
    string text;

    void describe(field_list& f) {
        f.add("text", text).number(1);
    }
};

int main() {
    const byte wire[] = {byte(0x0a), byte(0x01), byte(0xff)};
    println(encoding::protobuf::decode<note>(wire).error().message());
    encoding::protobuf::options o;
    o.check_utf8 = false;
    println(encoding::protobuf::decode<note>(wire, o)->text.size());
}
```

Output:

```text
offset 0 /text: a string field of invalid UTF-8
1
```

## See also

- [decode, merge](protobuf/decode.md)
- [sgcl::encoding::protobuf](protobuf/README.md)
