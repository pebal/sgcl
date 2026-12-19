[sgcl](../README.md) › [encoding](README.md) › [schema_type](schema_type.md)

# sgcl::encoding::schema_type::variety

```cpp
#include <sgcl/encoding/xml_schema.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct schema_type {
        enum class variety : uint8_t {
            simple,
            complex_simple_content,
            complex_element_only,
            complex_mixed,
            complex_empty
        };
    };
}
```

What a [schema_type](schema_type.md) is, its `kind`.

| Value | Description |
|---|---|
| `simple` | a simple type: a value, with its facets |
| `complex_simple_content` | a complex type of a value and attributes |
| `complex_element_only` | a complex type of elements, no text between them but white space |
| `complex_mixed` | a complex type of elements and text |
| `complex_empty` | a complex type of attributes alone |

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

    println(schema.type("urn:shop", "Item")->kind == encoding::schema_type::variety::complex_empty);
}
```

Output:

```text
true
```

## See also

- [schema_type](schema_type.md)
