[sgcl](../../README.md) › [encoding](../README.md) › [xml_schema](README.md)

# sgcl::encoding::xml_schema::elements

```cpp
vector<schema_element> elements() const;
```

The set's global element declarations, the roots a document may have, each a
[schema_element](../schema_element.md): its namespace, name, type, and whether it is nillable or abstract and of which
substitution group.

## Parameters

None.

## Return value

The declarations.

## Complexity

Linear in the global elements.

## Exceptions

None.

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

    for (const auto& e : schema.elements()) {
        println("{{{}}}{}: {}", e.namespace_uri, e.name, e.type);
    }
}
```

Output:

```text
{urn:shop}order: (anonymous)
```

## See also

- [type](type.md)
- [sgcl::encoding::xml_schema](README.md)
