[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::from_text

```cpp
static optional<money> from_text(string_view text) noexcept;
```

Returns the amount of a format's text, as [parse](parse.md) reads it, or `nullopt`: the other half of the text door of
[field_list](../../core/field_list/README.md), through which a JSON string, a CSV field or an XML attribute becomes a
money. A format reports a `nullopt` as a value of the wrong type at its place; a JSON number is not taken for an
amount.

## Parameters

| Parameter | Description |
|---|---|
| `text` | `"12.50 PLN"` or `"PLN 12.50"` |

## Return value

The amount, or `nullopt` when the text is not one.

## Complexity

Linear in the size of `text`, at most 1024 bytes, and at most 1024 as [to_string](to_string.md) writes its value.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

struct line {
    string item;
    math::money price;

    void describe(field_list& f) {
        f.add("item", item);
        f.add("price", price);
    }
};

int main() {
    auto read = encoding::json::parse<line>(R"({"item":"tea","price":"12.50 PLN"})");
    println("{}", read->price.to_string());

    auto number = encoding::json::parse<line>(R"({"item":"tea","price":12.5})");
    println("{}", number.has_value());
    println("{}", math::money::from_text("1 EURO").has_value());
}
```

Output:

```text
12.50 PLN
false
false
```

## See also

- [to_text](to_text.md): the reverse
- [parse](parse.md): the same with the error's place
- [sgcl::math::money](README.md)
