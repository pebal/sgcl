[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::one_of

```cpp
field& one_of(std::initializer_list<const char*> values) noexcept;
```

A string of the field that is one of the values, JSON Schema's `enum` of strings; an enum's own values are
[names](names.md). The constraint is checked where the value is read by JSON's typed reads ([json::parse\<T\>](../../encoding/json/parse.md),
[json::as\<T\>](../../encoding/json/as.md), the reader's `read<T>`), once the field is read: `invalid_value` at the value's place, with its path; and over a whole
value by [validate](../../encoding/validate.md). [json_schema::of](../../encoding/json_schema/of.md) writes it into the schema.

## Parameters

| Parameter | Description |
|---|---|
| `values` | the strings allowed |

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

struct shirt {
    string size;

    void describe(field_list& f) {
        f.add("size", size).one_of({"S", "M", "L"});
    }
};

int main() {
    println(encoding::json::parse<shirt>(R"({"size": "XL"})").error().message());
}
```

Output:

```text
1:10 /size: none of the values allowed
```

## See also

- [pattern](pattern.md)
- [names](names.md)
- [validate](../../encoding/validate.md)
- [sgcl::field_list::field](README.md)
