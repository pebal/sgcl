[sgcl](../../README.md) › [encoding](../README.md) › [xml](README.md)

# sgcl::encoding::xml::select

```cpp
expected<vector<xml>, error> select(const string& path) const noexcept;                                           // (1)
expected<vector<xml>, error> select(const string& path, const map<string, string>& namespaces) const noexcept;    // (2)
```

The tree nodes an XPath 1.0 expression selects with this node as its document's element, in document order:
`/catalog/book[@id='x']/title`. The expression is compiled at each call; one that runs over many trees, or whose value
is not a node-set (`count(//book)`), or that selects attributes, is an [xpath](../xpath/README.md).

1. Without prefixes.
2. The prefixes of the expression bound to namespaces.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the expression |
| `namespaces` | each prefix and its namespace's URI |

## Return value

The nodes ([xpath::select](../xpath/select.md)), or the [error](../error/README.md) of an expression that is not one
([xpath::parse](../xpath/parse.md)).

## Complexity

Linear in the size of the tree and of the expression, and the evaluation.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::xml::parse(R"(<catalog xmlns="urn:books"><book id="x"><title>Ulysses</title></book></catalog>)").value();
    auto titles = doc.select("/b:catalog/b:book[@id='x']/b:title", {{"b", "urn:books"}});
    println((*titles)[0].text());
    println(doc.select("/catalog/book").value().size());
}
```

Output:

```text
Ulysses
0
```

## See also

- [xpath](../xpath/README.md): an expression compiled once
- [child](child.md), [children](children.md): one step by name
- [sgcl::encoding::xml](README.md)
