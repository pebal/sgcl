[sgcl](../README.md) › [encoding](README.md) › [xml](xml/README.md)

# sgcl::encoding::xml::canonical_options

```cpp
#include <sgcl/encoding/xml.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class xml {
    public:
        struct canonical_options {
            canonical_method method = canonical_method::c14n_1_1;
            bool comments = false;
            vector<string> inclusive_prefixes;
            xml subtree;
            xml exclude;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::xml::canonical_options` is what a canonicalization ([canonical](xml/canonical.md)) takes: the method,
whether comments are kept, and which part of the tree is written — what XML Signature's references name. A plain
struct: set the fields that differ. [canonical_algorithm](xml/canonical_algorithm.md) gives the options of a URI.

## Member objects

| Object | Description |
|---|---|
| `method` | the [method](xml-canonical_method.md); `c14n_1_1` |
| `comments` | the #WithComments form: comments are written; `false` |
| `inclusive_prefixes` | the exclusive method: the prefixes of InclusiveNamespaces' PrefixList, rendered as the inclusive methods render them, `#default` for the default namespace; empty |
| `subtree` | a node of the tree whose subtree alone is written, with the namespaces and `xml:` attributes its ancestors give it (a Reference with `URI="#id"`); `xml()` for the whole tree |
| `exclude` | a node of the tree whose subtree is left out (the enveloped signature transform); `xml()` for none |

The nodes are named by identity: the handles [children](xml/children.md), [child](xml/child.md) or
[select](xml/select.md) gave from the same tree, not an equal node of another.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string text = R"(<doc><data>42</data><ds:Signature xmlns:ds="http://www.w3.org/2000/09/xmldsig#"/></doc>)";
    auto doc = encoding::xml::parse(text).value();
    auto o = encoding::xml::canonical_algorithm("http://www.w3.org/2001/10/xml-exc-c14n#").value();
    o.exclude = (*doc.select("//ds:Signature", {{"ds", "http://www.w3.org/2000/09/xmldsig#"}}))[0];
    println(doc.canonical(o));
}
```

Output:

```text
<doc><data>42</data></doc>
```

## See also

- [canonical, canonicalize](xml/canonical.md)
- [canonical_method](xml-canonical_method.md)
- [sgcl::encoding::xml](xml/README.md)
