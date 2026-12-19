[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::to_string

```cpp
string to_string() const;
```

Returns the amount's text, the amount at least at the currency's digits, a space and the code: 1.5 PLN is `"1.50 PLN"`,
1.505 PLN `"1.505 PLN"` (no digit dropped), 1250 JPY `"1250 JPY"`; `money()` is `"0"`. It is what
[parse](parse.md) reads back for an amount of a currency whose text is at most 1024 bytes, as every amount parse read
is (one made by arithmetic, whose scale grows with each product, may be longer), and what [to_text](to_text.md) gives
the formats; for people, in a locale, there is [format](format.md).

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
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    for (const char* text : {"1.5 PLN", "1.505 PLN", "PLN 7", "1.5 BHD", "-0.005 USD"}) {
        println("{}", math::money(text).to_string());
    }
}
```

Output:

```text
1.50 PLN
1.505 PLN
7.00 PLN
1.500 BHD
-0.005 USD
```

## See also

- [parse](parse.md): the reverse
- [format_value](format_value.md): the same text through `{}`, in a field
- [format](format.md): the text for people
- [sgcl::math::money](README.md)
