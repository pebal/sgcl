[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::schema_type

```cpp
#include <sgcl/encoding/xml_schema.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct schema_type {
        enum class variety : uint8_t;

        string namespace_uri;
        string name;
        variety kind = variety::simple;
        string base;
        optional<schema_particle> content;
        vector<schema_attribute> attributes;
        vector<string> enumeration;
        vector<string> patterns;
        optional<uint64_t> length;
        optional<uint64_t> min_length;
        optional<uint64_t> max_length;
        optional<string> min_inclusive;
        optional<string> min_exclusive;
        optional<string> max_inclusive;
        optional<string> max_exclusive;
        optional<uint32_t> total_digits;
        optional<uint32_t> fraction_digits;
        string item_type;
        vector<string> member_types;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::schema_type` is a type of a compiled set as [type](xml_schema/type.md) gives it to tools: plain
values, names resolved and written `"{namespace}local"` (`"local"` with no namespace), built-in types `"xs:decimal"`.
A complex type has its content model and attributes; a simple type, or a complex type of simple content, its facets.

## Member types

| Type | Definition |
|---|---|
| [variety](schema_type-variety.md) | `simple`, `complex_simple_content`, `complex_element_only`, `complex_mixed`, `complex_empty` |

## Member objects

| Object | Description |
|---|---|
| `namespace_uri` | its namespace; empty for none |
| `name` | its local name; empty for an anonymous type |
| `kind` | its [variety](schema_type-variety.md); `simple` |
| `base` | the type it derives from: `"xs:decimal"`, `"{urn:x}Address"` |
| `content` | a complex type's [content model](schema_particle.md) |
| `attributes` | the [attributes](schema_attribute.md) it takes, its bases' included |
| `enumeration` | the values it allows, as written |
| `patterns` | every pattern, its own and its bases' |
| `length`, `min_length`, `max_length` | the length facets |
| `min_inclusive`, `min_exclusive`, `max_inclusive`, `max_exclusive` | the bounds, as written |
| `total_digits`, `fraction_digits` | the digits facets |
| `item_type` | a list's item type |
| `member_types` | a union's member types |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto schema = encoding::xml_schema::parse(R"(
        <xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema"
                   targetNamespace="urn:shop" xmlns="urn:shop" elementFormDefault="qualified">
          <xs:element name="order">
            <xs:complexType>
              <xs:sequence>
                <xs:element name="item" type="Item" maxOccurs="unbounded"/>
              </xs:sequence>
              <xs:attribute name="id" type="xs:ID" use="required"/>
            </xs:complexType>
          </xs:element>
          <xs:complexType name="Item">
            <xs:attribute name="sku" type="Sku" use="required"/>
            <xs:attribute name="qty" type="xs:positiveInteger" default="1"/>
          </xs:complexType>
          <xs:simpleType name="Sku">
            <xs:restriction base="xs:string"><xs:pattern value="[A-Z]{2}-\d+"/></xs:restriction>
          </xs:simpleType>
        </xs:schema>)").value();

    auto sku = schema.type("urn:shop", "Sku").value();
    println(sku.kind == encoding::schema_type::variety::simple);
    println("{} {}", sku.base, sku.patterns.size());
}
```

Output:

```text
true
xs:string 1
```

## See also

- [xml_schema::type](xml_schema/type.md)
- [sgcl::encoding](README.md)
