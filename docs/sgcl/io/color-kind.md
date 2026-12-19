[sgcl](../README.md) › [io](README.md)

# sgcl::io::color::kind

```cpp
#include <sgcl/io/style.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class color {
    public:
        enum class kind : uint8_t { none, palette, rgb };
    };
}
```

What a [color](color/README.md) is, as its [type](color/type.md) says.

| Value | Description |
|---|---|
| `none` | the terminal's own colour |
| `palette` | an index of xterm's palette, the 16 named ones among them |
| `rgb` | red, green and blue in 24 bits |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::color::cyan.type() == io::color::kind::palette);
}
```

Output:

```text
true
```

## See also

- [color](color/README.md)
