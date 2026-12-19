[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::schema_particle

```cpp
#include <sgcl/encoding/xml_schema.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct schema_particle {
        enum class term : uint8_t;

        term kind = term::element;
        string element;
        uint64_t min = 1;
        uint64_t max = 1;
        vector<schema_particle> children;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::schema_particle` is a complex type's content model, or a part of it, in a
[schema_type](schema_type.md)'s `content`: an element, a wildcard, or a group of particles, with how many times it
occurs.

## Member types

| Type | Definition |
|---|---|
| [term](schema_particle-term.md) | `element`, `sequence`, `choice`, `all`, `any` |

## Member objects

| Object | Description |
|---|---|
| `kind` | what it is ([schema_particle::term](schema_particle-term.md)); `element` |
| `element` | an element's name, `"{namespace}local"`; a wildcard's namespaces (`"##any"`, `"##other"`, a list); a named model group's name |
| `min` | its `minOccurs`; 1 |
| `max` | its `maxOccurs`; `UINT64_MAX` for unbounded; 1 |
| `children` | a group's particles. A named model group is written out once a model and by its name alone where it comes again, so the model stays as large as the schema |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::xml_schema schema(R"(<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema">
        <xs:complexType name="List"><xs:sequence>
          <xs:element name="title" type="xs:string"/>
          <xs:element name="entry" type="xs:string" minOccurs="0" maxOccurs="unbounded"/>
        </xs:sequence></xs:complexType></xs:schema>)");
    auto list = schema.type("", "List").value();
    for (const auto& p : list.content->children) {
        println("{} {} {}", p.element, p.min, p.max == UINT64_MAX ? -1 : int64_t(p.max));
    }
}
```

Output:

```text
title 1 1
entry 0 -1
```

## See also

- [schema_type](schema_type.md)
- [sgcl::encoding](README.md)
