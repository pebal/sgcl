[sgcl](../README.md) › [office](README.md) › [cell_value](cell_value/README.md)

# sgcl::office::cell_value::kind

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class cell_value {
    public:
        enum class kind : uint8_t {
            empty,
            number,
            integer,
            text,
            boolean,
            date,
            formula
        };
    };
}
```

The kind of a [cell_value](cell_value/README.md), its [type](cell_value/type.md).

| Value | Description |
|---|---|
| `empty` | nothing: no cell written, or an empty one of a style |
| `number` | a `double` ([number](cell_value/number.md)) |
| `integer` | an integral value ([integer](cell_value/integer.md)), read back as a number |
| `text` | a text ([text](cell_value/text.md)) |
| `boolean` | a boolean ([boolean](cell_value/boolean.md)) |
| `date` | a date and time ([date](cell_value/date.md)), written as a serial in a date format |
| `formula` | a [formula](formula.md): its text and its cached value |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    println(office::cell_value(42).type() == office::cell_value::kind::integer);
    println(office::cell_value().type() == office::cell_value::kind::empty);
}
```

Output:

```text
true
true
```

## See also

- [type](cell_value/type.md)
- [sgcl::office::cell_value](cell_value/README.md)
