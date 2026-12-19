[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::to_text

```cpp
string to_text() const;
```

Returns [to_string](to_string.md)'s text, as the formats of the library take a type's text
([field_list](../../core/field_list/README.md)'s text door): a money in a JSON document is the string `"12.50 PLN"`,
never a number a reader might take for a double, and a CSV field or an XML attribute the same text.
[from_text](from_text.md) reads it back for an amount of a currency whose text is at most 1024 bytes, as every amount from_text read is.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the digits of the amount.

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
    line tea{"tea", math::money("12.5 PLN")};
    println("{}", encoding::json::stringify(tea).value());
}
```

Output:

```text
{"item":"tea","price":"12.50 PLN"}
```

## See also

- [from_text](from_text.md): the reverse
- [field_list](../../core/field_list/README.md): how a type takes part in the formats
- [sgcl::math::money](README.md)
