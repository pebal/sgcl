[sgcl](../README.md) › [encoding](README.md) › [schema_particle](schema_particle.md)

# sgcl::encoding::schema_particle::term

```cpp
#include <sgcl/encoding/xml_schema.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct schema_particle {
        enum class term : uint8_t {
            element,
            sequence,
            choice,
            all,
            any
        };
    };
}
```

What a [schema_particle](schema_particle.md) is, its `kind`.

| Value | Description |
|---|---|
| `element` | an element declaration, named by `element` |
| `sequence` | its `children` in order |
| `choice` | one of its `children` |
| `all` | its `children` in any order, each at most once |
| `any` | a wildcard: an element of the namespaces `element` names |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::xml_schema schema(R"(<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema">
        <xs:complexType name="Pair">
          <xs:choice><xs:element name="a"/><xs:any namespace="##other"/></xs:choice>
        </xs:complexType></xs:schema>)");
    auto content = schema.type("", "Pair")->content.value();
    println(content.kind == encoding::schema_particle::term::choice);
    println(content.children.size());
    println(content.children[1].kind == encoding::schema_particle::term::any);
}
```

Output:

```text
true
2
true
```

## See also

- [schema_particle](schema_particle.md)
