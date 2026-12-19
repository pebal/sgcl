[sgcl](../../README.md) › [encoding](../README.md) › [xpath](README.md)

# sgcl::encoding::xpath::select, nodes

```cpp
vector<xml> select(const xml& tree) const noexcept;                                       // (1)
vector<node> nodes(const xml& tree) const noexcept;                                       // (2)
expected<vector<xml>, error> select(const xml& tree, const options& o) const noexcept;    // (3)
expected<vector<node>, error> nodes(const xml& tree, const options& o) const noexcept;    // (4)
```

The nodes of the node-set the expression selects in the tree, in document order, without duplicates.

1. The tree nodes among them: elements, texts, comments, instructions; the root as the node given. Attributes and
   namespace nodes, which are no tree nodes, are left out: [nodes](select.md) gives them.
2. Every node, each a [node](../xpath-node.md) with its kind, name and string-value.
- (3–4) The same within the bound of `o` ([options](../xpath-options.md)): the nodes the run visits on its axes and
  the predicates it evaluates, at most `max_nodes`, for an expression or a tree from outside.

An expression of another type ([type](type.md)) gives none.

## Parameters

| Parameter | Description |
|---|---|
| `tree` | the node under the root the expression starts at |
| `o` | the bound of the run |

## Return value

- (1–2) The nodes.
- (3–4) The same, or the [error](../error/README.md) `limit_exceeded` (without a place) when the run does more than
  `o.max_nodes`.

## Complexity

Linear in the size of the tree to lay it out, with the `namespace` axis also in the namespaces in scope at each
element; then for each step in the nodes of its axis from each node it is given. Predicates that keep a node by the
node alone (`[@x]`: none whose value is a number, none that calls `position()` or `last()`) are evaluated once a
node over all the nodes the step reaches, and on an axis whose sets overlap (`following`, `preceding`, the siblings,
`descendant`) that is one pass over the tree for all the nodes together. A step whose first predicate is a number
(`following::p[1]`), and the last step of a path a predicate asks only whether it has a node (`[following::q]`),
take each axis only as far as that position, through an index of the step's nodes made once when the walks would
pass the tree. A step whose predicates look at the position in another way (`[@x][1]`, `[position() < 3]`,
`[last()]`) filters the axis of each node it is given: the nodes times their axes. A comparison of two node-sets is
linear in the length of their string-values, and `id()` indexes the document once. With the `namespace` axis the
namespace nodes laid out are bounded: past 64 times the document's other nodes (and a million), as a root of
thousands of declarations over thousands of elements would make, the expression gives no result (no nodes, `""`,
NaN, `false`). (3–4) stop within one walk of an axis or one string-value past `o.max_nodes`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::xml::parse(R"(<catalog><book id="b1"><title>Moby Dick</title></book>
        <book id="b2"><title>Ulysses</title></book></catalog>)").value();
    for (const auto& title : encoding::xpath("//book[@id='b2']/title").select(doc)) {
        println(title.text());
    }
    for (const auto& id : encoding::xpath("//book/@id").nodes(doc)) {
        println("{}={}", id.name, id.text);
    }
}
```

Output:

```text
Ulysses
id=b1
id=b2
```

## See also

- [string_of, number_of, boolean_of](string_of.md)
- [xpath::options](../xpath-options.md)
- [xml::select](../xml/select.md)
- [sgcl::encoding::xpath](README.md)
