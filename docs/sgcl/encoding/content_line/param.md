[sgcl](../../README.md) › [encoding](../README.md) › [content_line](README.md)

# sgcl::encoding::content_line::params, param

```cpp
slice<const parameter> params() const noexcept;                                   // (1)
optional<string> param(string_view name) const noexcept;                          // (2)
string param(string_view name, const string& fallback) const noexcept;            // (3)
optional<string> param(std::same_as<std::nullptr_t> auto) const = delete;         // (4)
string param(std::same_as<std::nullptr_t> auto, const string&) const = delete;    // (5)
```

1. The [parameters](../content_line-parameter.md) in order.
2. The first value of the parameter of the name (in any case), or `nullopt`.
3. The same, or `fallback`.
- (4–5) Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
  pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the parameter's name |
| `fallback` | what (3) gives when there is none |

## Return value

- (1) The parameters, a [slice](../../core/slice/README.md) of the buffer they lie in, nothing copied: they live as long
  as any slice of them, after the line is gone; a line [with_group](with_param.md) made shares them.
- (2–3) The value.

## Complexity

- (1) Constant.
- (2–3) Linear in the parameters.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto line = encoding::content_line::parse("TEL;TYPE=work,voice;PREF=1:tel:+1-555-0100").value();
    for (const auto& [name, values] : line.params()) {
        println("{} = {} value(s)", name, values.size());
    }
    println("{} {} {}", line.param("type"), line.param("PREF", "0"), line.param("CN", "none"));
}
```

Output:

```text
TYPE = 2 value(s)
PREF = 1 value(s)
"work" 1 none
```

## See also

- [with_param](with_param.md)
- [sgcl::encoding::content_line](README.md)
