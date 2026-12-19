[sgcl](../README.md) › [encoding](README.md) › [xpath](xpath/README.md)

# sgcl::encoding::xpath::result_type

```cpp
#include <sgcl/encoding/xpath.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class xpath {
    public:
        enum class result_type : uint8_t {
            node_set,
            boolean,
            number,
            string
        };
    };
}
```

The four types of XPath 1.0's values (§1), what [type](xpath/type.md) says an expression gives; known when it is
compiled.

| Value | Description |
|---|---|
| `node_set` | nodes without duplicates, in document order: a location path, a union, a filter of one, `id()` |
| `boolean` | `true` or `false`: a comparison, `and`, `or`, `not()`, `contains()`... |
| `number` | a double: arithmetic, `count()`, `sum()`, `string-length()`... |
| `string` | a string: a literal, `string()`, `concat()`, `substring()`... |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (const char* e : {"//a", "count(//a)", "//a = 1", "name(/*)"}) {
        auto t = encoding::xpath(e).type();
        println("{} {}", e, int(t));
    }
}
```

Output:

```text
//a 0
count(//a) 2
//a = 1 1
name(/*) 3
```

## See also

- [type](xpath/type.md)
- [sgcl::encoding::xpath](xpath/README.md)
