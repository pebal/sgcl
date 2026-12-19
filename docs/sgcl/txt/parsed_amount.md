[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::parsed_amount

```cpp
#include <sgcl/txt/number_parse.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct parsed_amount {
        string number;
        txt::currency currency;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::parsed_amount` is an amount [parse_currency](parse_currency.md) read: the number as exact decimal text,
which an amount of money wants rather than a double, and the [currency](currency/README.md) it was written with.

## Member objects

| Field | Description |
|---|---|
| `number` | the number, decimal text with a point: `"-1234.56"` |
| `currency` | the currency of the symbol or code in the text |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::parsed_amount a = *txt::parse_currency("1 234,56 zł", txt::locale("pl"));
    println("{} {} {}", a.number, a.currency.code(), a.currency.digits());
}
```

Output:

```text
1234.56 PLN 2
```

## See also

- [parse_currency](parse_currency.md)
- [sgcl::txt](README.md)
