[sgcl](../../README.md) › [encoding](../README.md) › [xml](../xml/README.md)

# sgcl::encoding::xml::builder

```cpp
#include <sgcl/encoding/xml.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class xml {
    public:
        class builder;
    };

    class xml::builder {
    public:
        using families = sgcl::families<encoding::family::builder>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::xml::builder` makes an element an attribute and a child at a time, and hands it out as an
[xml](../xml/README.md) node when it is done. The node's own [push_back](../xml/push_back.md) copies the array of children
each time, and [set](../xml/set.md) the array of attributes, so an element of n children or attributes made by
them costs n²; the builder gathers the attributes and the children in lists of its own and makes the node once, in
[build](build.md).

## Rules

- The name of the element and of each attribute is checked when it is given: one that is not a qualified name is
  `invalid_argument`, as `push_back(xml())` is.
- The namespaces of the element and of its attributes are found when the element is built, from what the element
  itself tells: its `xmlns` declarations and its own prefix. An element whose declarations do not name its prefix
  is in no namespace, but for the prefix `xml`, as the [constructor](../xml/xml.md) of a node makes it.
- `build()` leaves the builder empty, with the same name, ready for the next element.
- A copy of a builder has lists of its own.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](xml-builder.md) | a builder of an element of a name |

#### Modifiers

| Function | Description |
|---|---|
| [set](set.md) | sets an attribute |
| [push_back](push_back.md) | adds a node as the last child |
| [build](build.md) | the element; the builder is left empty |

## Complexity

- `set`: linear in the number of attributes set.
- `push_back`: amortized constant.
- `build`: constant in the children, whose list the node takes over; in the attributes, linear for each one with a
  prefix and each declaration, whose namespace is looked up among them: quadratic at worst.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::xml::builder list("list");
    for (int i : range(3)) {
        list.push_back(encoding::xml("item", to_string(i * i)));
    }
    println(list.build().to_string());
}
```

Output:

```text
<list><item>0</item><item>1</item><item>4</item></list>
```

## See also

- [xml::push_back](../xml/push_back.md), [xml::set](../xml/set.md): one change, a new node
- [writer](../xml-writer/README.md): XML of any length onto a stream, without a tree
- [family::builder](../family/builder.md): the family it declares
- [sgcl::encoding::xml](../xml/README.md)
