[sgcl](../../README.md) › [encoding](../README.md) › [avro_schema](README.md)

# sgcl::encoding::avro_schema::parse

```cpp
static expected<avro_schema, error> parse(const string& json_text);
```

A schema of its JSON text: a primitive's name (`"string"`), a type's object, or a union's array. Named types are
resolved against the names defined before them, in the specification's order.

## Parameters

| Parameter | Description |
|---|---|
| `json_text` | the schema's JSON |

## Return value

The schema, or the [error](../error/README.md): the JSON's error with its place, a schema the specification does
not allow, named (`"avro schema: an undefined name: \"foo\""`), or a decimal's precision or scale past 2^31 - 1
(`invalid_value`); `limit_exceeded` for defaults that encode past 4096 and 16 bytes a byte of the text.

## Complexity

O(n log n) in the text (names in a tree, an enum's symbols, a record's fields and a union's branches sorted), and
each field's default encoded once, at most 4096 and 16 bytes a byte of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto color = encoding::avro_schema::parse(
        R"({"type": "enum", "name": "Color", "symbols": ["RED", "GREEN"]})");
    println(color->canonical());
    println(encoding::avro_schema::parse(R"({"type": "Colour"})").error().message());
}
```

Output:

```text
{"name":"Color","type":"enum","symbols":["RED","GREEN"]}
offset 0: avro schema: an undefined name: "Colour"
```

## See also

- [sgcl::encoding::avro_schema](README.md)
