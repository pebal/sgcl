[sgcl](../../README.md) › [encoding](../README.md) › [avro_schema](README.md)

# sgcl::encoding::avro_schema::avro_schema

```cpp
avro_schema() noexcept;                           // (1)
explicit avro_schema(const string& json_text);    // (2)
```

1. An empty schema: `false` as a [bool](operator_bool.md).
2. A schema written in the program, as [parse](parse.md) reads it.

The copy and the move are the implicit ones and share the schema: a moved-from schema keeps it.

## Parameters

| Parameter | Description |
|---|---|
| `json_text` | the schema's JSON |

## Complexity

- (1) Constant.
- (2) O(n log n) in the text, as [parse](parse.md).

## Exceptions

- (1) None.
- (2) [bad_expected_access](../../core/bad_expected_access/README.md)`<encoding::error>` for a text that is no schema,
  carrying the error [parse](parse.md) returns for it.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(bool(encoding::avro_schema()));
    encoding::avro_schema ids(R"({"type": "array", "items": "long"})");
    println(ids.canonical());
}
```

Output:

```text
false
{"type":"array","items":"long"}
```

## See also

- [parse](parse.md)
- [sgcl::encoding::avro_schema](README.md)
