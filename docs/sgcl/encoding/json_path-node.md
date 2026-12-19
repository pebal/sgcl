[sgcl](../README.md) › [encoding](README.md) › [json_path](json_path/README.md)

# sgcl::encoding::json_path::node

```cpp
#include <sgcl/encoding/json_path.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class json_path {
    public:
        struct node {
            string path;
            json value;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::json_path::node` is a value a [json_path](json_path/README.md) selected and its normalized path
(RFC 9535 §2.7): `$`, then `['name']` for each member, in single quotes with `\'`, `\\` and the escapes of the controls,
and `[i]` for each element; a normalized path is itself a query that selects the node again. It works with
`[path, value]`.

## Member objects

| Object | Description |
|---|---|
| `path` | the normalized path |
| `value` | the value |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::json::parse(R"({"a": [1, {"it's": 2}]})").value();
    for (const auto& [path, value] : encoding::json_path("$..*").nodes(doc)) {
        println("{} = {}", path, value.to_string());
    }
}
```

Output:

```text
$['a'] = [1,{"it's":2}]
$['a'][0] = 1
$['a'][1] = {"it's":2}
$['a'][1]['it\'s'] = 2
```

## See also

- [select, nodes](json_path/select.md)
- [sgcl::encoding::json_path](json_path/README.md)
