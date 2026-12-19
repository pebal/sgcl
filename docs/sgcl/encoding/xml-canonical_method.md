[sgcl](../README.md) › [encoding](README.md) › [xml](xml/README.md)

# sgcl::encoding::xml::canonical_method

```cpp
#include <sgcl/encoding/xml.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class xml {
    public:
        enum class canonical_method : uint8_t {
            c14n_1_0,
            c14n_1_1,
            exclusive
        };
    };
}
```

The canonicalizations of XML that [canonical](xml/canonical.md) writes. They write a whole tree the same way; they
differ in a subtree's context.

| Value | Description |
|---|---|
| `c14n_1_0` | Canonical XML 1.0: a subtree's apex renders every namespace in scope and inherits every `xml:` attribute of its ancestors |
| `c14n_1_1` | Canonical XML 1.1: the same, but of the `xml:` attributes only `xml:lang` and `xml:space`, with `xml:base` joined from the ancestors' (§2.4's join: a relative base joined to a relative one stays relative, `../` kept, a fragment left out) and `xml:id` not inherited |
| `exclusive` | Exclusive XML Canonicalization 1.0: each element renders only the namespaces it and its attributes use (and InclusiveNamespaces'), and inherits no `xml:` attribute — a subtree canonicalizes the same wherever it is put |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::xml::parse(R"(<r xmlns:a="urn:a" xmlns:u="urn:unused" xml:lang="pl"><a:x/></r>)").value();
    for (auto m : {encoding::xml::canonical_method::c14n_1_1, encoding::xml::canonical_method::exclusive}) {
        encoding::xml::canonical_options o;
        o.method = m;
        o.subtree = doc.children()[0];
        println(doc.canonical(o));
    }
}
```

Output:

```text
<a:x xmlns:a="urn:a" xmlns:u="urn:unused" xml:lang="pl"></a:x>
<a:x xmlns:a="urn:a"></a:x>
```

## See also

- [canonical_options](xml-canonical_options.md)
- [sgcl::encoding::xml](xml/README.md)
