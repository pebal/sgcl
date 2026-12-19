[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::schema_options

```cpp
#include <sgcl/encoding/xml_schema.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct schema_options {
        optional<io::fs> resolve;
        map<string, string> locations;
        size_t max_documents = 256;
        size_t max_components = 1u << 20;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::schema_options` is how an [xml_schema](xml_schema/README.md) set is compiled: where the documents
that `xs:include`, `xs:import` and `xs:redefine` name are found, and how large the set may be. A fields struct:
`{.resolve = tree}`.

## Member objects

| Object | Description |
|---|---|
| `resolve` | the file tree the documents are found in, a location relative to the document that names it; none: only the documents given ([load](xml_schema/load.md) takes its own tree). A location above the tree's root or absolute is refused; one of a network (`scheme://`) is never fetched, its import taken as an import of the namespace alone |
| `locations` | namespace to location, for an import with no `schemaLocation`: a catalog |
| `max_documents` | schema documents in one set; 256 |
| `max_components` | declarations, definitions and particles in one set; 2^20 |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("units.xsd", R"(<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema"
                                               targetNamespace="urn:u">
        <xs:simpleType name="Kg"><xs:restriction base="xs:decimal"/></xs:simpleType>
        </xs:schema>)").value();
    encoding::schema_options o{.resolve = tree, .locations = {{"urn:u", "units.xsd"}}};
    auto schema = encoding::xml_schema::parse(R"(<xs:schema
            xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:u="urn:u">
        <xs:import namespace="urn:u"/>
        <xs:element name="weight" type="u:Kg"/></xs:schema>)", o);
    println(schema->validate(string("<weight>2.5</weight>")).has_value());
}
```

Output:

```text
true
```

## See also

- [xml_schema::parse](xml_schema/parse.md), [load](xml_schema/load.md)
- [sgcl::encoding](README.md)
