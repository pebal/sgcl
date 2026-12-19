[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::schema_element

```cpp
#include <sgcl/encoding/xml_schema.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct schema_element {
        string namespace_uri;
        string name;
        string type;
        bool nillable = false;
        bool abstract = false;
        string substitution_group;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::schema_element` is a global element declaration of a set, as
[elements](xml_schema/elements.md) gives it: plain values, names resolved.

## Member objects

| Object | Description |
|---|---|
| `namespace_uri` | its namespace; empty for none |
| `name` | its local name |
| `type` | its type: `"xs:string"`, `"{urn:x}Address"`, `"(anonymous)"` for a type of its own |
| `nillable` | whether `xsi:nil` may empty it |
| `abstract` | whether it stands only through its substitution group |
| `substitution_group` | the head it substitutes for, `"{namespace}local"`; empty for none |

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

    auto order = schema.elements()[0];
    println("{} {} {} {}", order.name, order.type, order.nillable, order.abstract);
}
```

Output:

```text
order (anonymous) false false
```

## See also

- [xml_schema::elements](xml_schema/elements.md)
- [sgcl::encoding](README.md)
