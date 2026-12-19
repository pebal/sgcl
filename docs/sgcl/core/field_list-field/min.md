[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::min, max

```cpp
field& min(double v) noexcept;    // (1)
field& max(double v) noexcept;    // (2)
```

A number of the field no less than (1) or no more than (2) the bound: an integer, a float, an enum's value (an
unsigned type's as the unsigned number it is); an
optional's or a pointer's value when there is one. The constraint is checked where the value is read by JSON's typed reads ([json::parse\<T\>](../../encoding/json/parse.md),
[json::as\<T\>](../../encoding/json/as.md), the reader's `read<T>`), once the field is read: `invalid_value` at the value's place, with its path; and over a whole
value by [validate](../../encoding/validate.md). [json_schema::of](../../encoding/json_schema/of.md) writes it into the schema.

## Parameters

| Parameter | Description |
|---|---|
| `v` | the bound, inclusive |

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

struct reading {
    double celsius = 0;

    void describe(field_list& f) {
        f.add("celsius", celsius).min(-273.15).max(1000);
    }
};

int main() {
    println(encoding::json::parse<reading>(R"({"celsius": -300})").error().message());
}
```

Output:

```text
1:13 /celsius: less than the minimum -273.15
```

## See also

- [length](length.md)
- [validate](../../encoding/validate.md)
- [sgcl::field_list::field](README.md)
