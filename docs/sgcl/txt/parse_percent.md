[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::parse_percent

```cpp
expected<double, number_parse_error> parse_percent(string_view text, const locale& l = {}) noexcept;
```

A percent as the locale writes it, read as its fraction: `12,5 %` in Polish and `12.5%` in English are 0.125.
`parse_number(text, l, {.style = number_style::percent})`, the percent sign required where the locale's pattern has it.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text |
| `l` | the locale whose form it is |

## Return value

The fraction, or a [number_parse_error](number_parse_error/README.md).

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println(*txt::parse_percent("12,5 %", txt::locale("pl")));
    println(*txt::parse_percent("12,5%", txt::locale("pl")));
    println(*txt::parse_percent("12.5%", txt::locale("en")));
    println(txt::parse_percent("12,5", txt::locale("pl")).has_value());
}
```

Output:

```text
0.125
0.125
0.125
false
```

## See also

- [parse_number](parse_number.md)
- [sgcl::txt](README.md)
