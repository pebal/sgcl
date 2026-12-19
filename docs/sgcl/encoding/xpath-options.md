[sgcl](../README.md) › [encoding](README.md) › [xpath](xpath/README.md)

# sgcl::encoding::xpath::options

```cpp
#include <sgcl/encoding/xpath.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class xpath {
    public:
        struct options {
            size_t max_nodes = size_t(1) << 20;
        };
    };
}
```

`sgcl::encoding::xpath::options` is the bound of a run of [select, nodes](xpath/select.md) and
[string_of, number_of, boolean_of](xpath/string_of.md) given them: the work the run may do, counted in nodes. An
expression of a few bytes can make far more work than its tree holds: predicates one inside another over descendant
axes, `//*[.//*[.//*[@x]]]`, visit about n^k nodes of a tree of n for k of them, a path from the root in a predicate,
`//*[//q]`, walks the whole tree for every node tested, and `//*[contains(/, 'x')]` copies the text of the whole
document for every element. A program that runs an expression from outside sets it by name:
`x.select(doc, {.max_nodes = 100000})`. The forms without options have no bound.

## Rules

- Counted are the nodes each step visits on its axis, from every node it is given, and each evaluation of a
  predicate for a node, the predicates inside other predicates included, each time they run, and the expression's
  own evaluation; and each string-value the run reads (`string()`, a comparison, `contains()`, `sum()`, `id()`), as
  the nodes of the subtree it walks for an element or the root and a node for every 64 bytes it copies. A run of exactly `max_nodes` gives its value; one more is `errc::limit_exceeded`, the error
  without a place.
- The count is checked as each axis is walked, each predicate is called and each string-value is read, so a run past
  the bound stops within one walk of an axis or one string-value after it, never at the end of an evaluation that
  would take hours.

## Member objects

| Member | Description |
|---|---|
| `size_t max_nodes = size_t(1) << 20` | the nodes a run may visit and the predicates it may evaluate in all: past it `errc::limit_exceeded` |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::xml::parse("<a><b/><b/></a>").value();
    encoding::xpath bs("//b");
    auto within = bs.select(doc, {.max_nodes = 8});   // the run, 4 nodes on descendant-or-self and 3 children
    println("{}", within.value().size());
    auto past = bs.select(doc, {.max_nodes = 7});
    println("{}", past.error().code() == encoding::errc::limit_exceeded);
}
```

Output:

```text
2
true
```

## See also

- [select, nodes](xpath/select.md)
- [string_of, number_of, boolean_of](xpath/string_of.md)
- [json_path::options](json_path-options.md): the same for JSONPath
- [sgcl::encoding::xpath](xpath/README.md)
