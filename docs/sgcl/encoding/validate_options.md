[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::validate_options

```cpp
#include <sgcl/encoding/xml_schema.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct validate_options {
        size_t max_violations = 100;
        bool lax_unknown_root = false;
        uint32_t max_depth = 512;
    };
}
```

`sgcl::encoding::validate_options` is how a [validation](xml_schema/validate.md) goes: how many violations it
gathers, what it does with a root the schema does not declare, and how deep a document may nest.

## Rules

- Plain data: it holds no pointer and lives anywhere.

## Member objects

| Object | Description |
|---|---|
| `max_violations` | the violations kept, at most; 100. The one past them stops the validation, a last violation of its own at its place saying so, `the validation stopped: 101 violations against max_violations 100`; 0 acts as 1 |
| `lax_unknown_root` | a root element the set does not declare is passed over, not a violation; `false` |
| `max_depth` | elements nested deeper are a violation, and the rest of the document is not read; 512 |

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

    string order = R"(<order xmlns="urn:shop" id="o1">
                        <item sku="AB-1" qty="0"/><item sku="ab"/><note/></order>)";

    println(schema.validate(order, {.max_violations = 1}).error().size());
    println(schema.validate(string("<memo/>"), {.lax_unknown_root = true}).has_value());
}
```

Output:

```text
2
true
```

## See also

- [xml_schema::validate](xml_schema/validate.md)
- [sgcl::encoding](README.md)
