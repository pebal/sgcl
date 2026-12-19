[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::oneof

```cpp
field& oneof(std::initializer_list<const char*> names, std::initializer_list<uint32_t> numbers) noexcept;
```

[protobuf](../../encoding/protobuf/README.md): an `optional<variant<...>>` written as a protobuf `oneof`: each alternative of the
variant a field of its own, with its name (in proto3's JSON) and its number, in the order of the variant's
alternatives. `nullopt` is no field set; a reader sets the alternative of the last such field it meets.

## Parameters

| Parameter | Description |
|---|---|
| `names` | the alternatives' names |
| `numbers` | the alternatives' numbers |

## Return value

This field, for the next option.

## Complexity

Linear in the alternatives.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct contact {
    string name;
    optional<variant<string, int64_t>> reach;

    void describe(field_list& f) {
        f.add("name", name).number(1);
        f.add("reach", reach).oneof({"email", "phone"}, {2, 3});
    }
};

int main() {
    contact c{"Ala", variant<string, int64_t>(int64_t(48123))};
    println(encoding::hex::encode(encoding::protobuf::encode(c)));
    println(encoding::protobuf::to_json(c).to_string());
}
```

Output:

```text
0a03416c6118fbf702
{"name":"Ala","phone":"48123"}
```

## See also

- [tagged](tagged.md): a variant in JSON
- [protobuf](../../encoding/protobuf/README.md)
- [sgcl::field_list::field](README.md)
