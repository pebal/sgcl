[sgcl](../../README.md) › [io](../README.md) › [color](README.md)

# sgcl::io::color::type

```cpp
constexpr kind type() const noexcept;
```

Returns what the colour is ([kind](../color-kind.md)).

## Parameters

None.

## Return value

`kind::none`, `kind::palette` or `kind::rgb`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::color::rgb(1, 2, 3).type() == io::color::kind::rgb);
}
```

Output:

```text
true
```

## See also

- [kind](../color-kind.md)
- [sgcl::io::color](README.md)
