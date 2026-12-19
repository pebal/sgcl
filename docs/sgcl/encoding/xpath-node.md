[sgcl](../README.md) › [encoding](README.md) › [xpath](xpath/README.md)

# sgcl::encoding::xpath::node

```cpp
#include <sgcl/encoding/xpath.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class xpath {
    public:
        struct node {
            xpath::kind kind;
            xml value;
            string name;
            string text;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::xpath::node` is a node of a node-set an [xpath](xpath/README.md) selected, which
[nodes](xpath/select.md) gives: its [kind](xpath-kind.md), the tree node, its name and its string-value (§5).

## Member objects

| Object | Description |
|---|---|
| `kind` | the kind of the node |
| `value` | the [xml](xml/README.md) node; of an attribute or a namespace node the element it belongs to; of the root the node the expression ran over |
| `name` | an element's or an attribute's name as the document writes it, an instruction's target, a namespace node's prefix; empty for the rest |
| `text` | the string-value: of an element and the root every text under it, of an attribute its value, of a namespace node its URI |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::xml::parse("<book id='b1' lang='pl'><title>Pan Tadeusz</title></book>").value();
    for (const auto& n : encoding::xpath("/book/@* | //title").nodes(doc)) {
        println("{} = {}", n.name, n.text);
    }
}
```

Output:

```text
id = b1
lang = pl
title = Pan Tadeusz
```

## See also

- [select, nodes](xpath/select.md)
- [sgcl::encoding::xpath](xpath/README.md)
