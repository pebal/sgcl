[sgcl](../../README.md) › [encoding](../README.md) › [json_schema](README.md)

# sgcl::encoding::json_schema::work_budget

```cpp
uint64_t work_budget(const json& instance) const noexcept;
```

The steps a validation of the value may take, a step a schema object entered (a `$ref` or an applicator entering a
target again counted again) or a unit of a keyword's work over the value: `work_budget` of the
[options](../json_schema-options.md) the schema was compiled with, or, when that is 0, the bound it stands for, 16
a unit of the schema and of the value, and 65 536 (a unit is a value and a byte of each string and key, about a byte
of their compact text; a number of several digits counts one). A validation past it stops ([the
work](README.md#rules)).

## Parameters

| Parameter | Description |
|---|---|
| `instance` | the value |

## Return value

The bound; `UINT64_MAX` where the derived one would pass the type.

## Complexity

Constant when the option is set; otherwise linear in the value, which is walked to count its units.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto schema = encoding::json::parse(R"({"type": "string"})").value();
    auto value = encoding::json(string("abc"));
    auto derived = encoding::json_schema::compile(schema).value();
    auto set = encoding::json_schema::compile(schema, {.work_budget = 1000}).value();
    println(derived.work_budget(value));
    println(set.work_budget(value));
}
```

Output:

```text
65792
1000
```

## See also

- [valid](valid.md)
- [validate](validate.md)
- [json_schema::options](../json_schema-options.md)
- [sgcl::encoding::json_schema](README.md)
