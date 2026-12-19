[sgcl](../../README.md) › [encoding](../README.md) › [json_schema](README.md)

# sgcl::encoding::json_schema::valid

```cpp
bool valid(const json& instance) const noexcept;
```

Whether the value is valid against the schema: the walk ends at the first keyword that fails, and no message is
made (one names the value it failed on). Safe from any number of threads at once. A validation past its work budget
(`work_budget` of the [options](../json_schema-options.md)) stops, and the value is then not valid.

[validate](validate.md) gives no violation exactly when valid is `true`, but at the work budget's stop: validate walks
a failing branch to its end where valid leaves it at its first failure, so it may spend its budget where valid did
not.

## Parameters

| Parameter | Description |
|---|---|
| `instance` | the value |

## Return value

`true` when it is valid; `false` when it is not, or when the validation stopped at its work budget.

## Complexity

Linear in the value, for most schemas (see [the cost](README.md#how-it-works)); at most the work budget's steps are
taken.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto schema = encoding::json_schema::parse(R"({
        "$id": "https://example.com/order.json",
        "type": "object",
        "required": ["id", "items"],
        "properties": {
            "id": {"type": "string", "pattern": "^[A-Z]{2}-[0-9]+$"},
            "items": {"type": "array", "minItems": 1, "items": {"$ref": "#/$defs/item"}}
        },
        "$defs": {
            "item": {"type": "object", "required": ["sku", "qty"],
                     "properties": {"sku": {"type": "string"},
                                    "qty": {"type": "integer", "minimum": 1}}}
        }
    })").value();
    for (const char* text : {R"({"id": "PL-1", "items": [{"sku": "A", "qty": 1}]})",
                             R"({"id": "pl-1", "items": []})"}) {
        println(schema.valid(encoding::json::parse(text).value()));
    }
}
```

Output:

```text
true
false
```

## See also

- [validate](validate.md)
- [work_budget](work_budget.md)
- [sgcl::encoding::json_schema](README.md)
