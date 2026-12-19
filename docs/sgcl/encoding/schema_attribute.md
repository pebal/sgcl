[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::schema_attribute

```cpp
#include <sgcl/encoding/xml_schema.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct schema_attribute {
        string namespace_uri;
        string name;
        string type;
        bool required = false;
        optional<string> fixed;
        optional<string> default_value;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::schema_attribute` is an attribute a complex type takes, in a [schema_type](schema_type.md)'s
`attributes`: plain values, names resolved.

## Member objects

| Object | Description |
|---|---|
| `namespace_uri` | its namespace; empty for none |
| `name` | its local name |
| `type` | its simple type: `"xs:ID"`, `"{urn:x}Code"` |
| `required` | whether a document must give it |
| `fixed` | the one value it may have, when fixed |
| `default_value` | the value it has when not given |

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

    auto item = schema.type("urn:shop", "Item").value();
    for (const auto& a : item.attributes) {
        println("{}: {} {} {}", a.name, a.type, a.required, a.default_value.value_or("-"));
    }
}
```

Output:

```text
sku: {urn:shop}Sku true -
qty: xs:positiveInteger false 1
```

## See also

- [schema_type](schema_type.md)
- [sgcl::encoding](README.md)
