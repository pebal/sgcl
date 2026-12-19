[sgcl](../README.md) › [encoding](README.md) › [xpath](xpath/README.md)

# sgcl::encoding::xpath::kind

```cpp
#include <sgcl/encoding/xpath.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class xpath {
    public:
        enum class kind : uint8_t {
            root,
            element,
            text,
            comment,
            instruction,
            attribute,
            namespace_node
        };
    };
}
```

The seven kinds of node of XPath 1.0's data model (§5), what a [node](xpath-node.md) of a result is.

| Value | Description |
|---|---|
| `root` | the document above the node given |
| `element` | an element |
| `text` | a text |
| `comment` | a comment |
| `instruction` | a processing instruction |
| `attribute` | an attribute; `xmlns` attributes are namespace nodes, not attributes |
| `namespace_node` | a namespace in scope on an element, its prefix and its URI |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::xml::parse("<a x='1'>t</a>").value();
    for (const auto& n : encoding::xpath("/ | /a | /a/@x | /a/text()").nodes(doc)) {
        println(n.kind == encoding::xpath::kind::attribute ? "attribute" : n.kind == encoding::xpath::kind::text ? "text" : "other");
    }
}
```

Output:

```text
other
other
attribute
text
```

## See also

- [xpath::node](xpath-node.md)
- [sgcl::encoding::xpath](xpath/README.md)
