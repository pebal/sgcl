[sgcl](../../README.md) › [encoding](../README.md) › [xml_schema](README.md)

# sgcl::encoding::xml_schema::type

```cpp
optional<schema_type> type(const string& namespace_uri, const string& name) const;
```

A named type of the set as a [schema_type](../schema_type.md): its variety, its base, a complex type's content
model and attributes, a simple type's facets (the patterns its bases add included), a list's item type, a union's
members. Names inside it are resolved and written `{namespace}local`, built-in types `xs:decimal`.

## Parameters

| Parameter | Description |
|---|---|
| `namespace_uri` | the type's namespace; empty for none |
| `name` | its local name |

## Return value

The type, or `nullopt` when the set has none of the name.

## Complexity

Linear in the type's model and facets.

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

    auto item = schema.type("urn:shop", "Item").value();
    for (const auto& a : item.attributes) {
        auto value = a.default_value.value_or("-");
        println("{} {} required {} default {}", a.name, a.type, a.required, value);
    }
    auto sku = schema.type("urn:shop", "Sku").value();
    println("{} {}", sku.base, sku.patterns[0]);
    println(schema.type("urn:shop", "Order").has_value());
}
```

Output:

```text
sku {urn:shop}Sku required true default -
qty xs:positiveInteger required false default 1
xs:string [A-Z]{2}-\d+
false
```

## See also

- [schema_type](../schema_type.md)
- [elements](elements.md)
- [sgcl::encoding::xml_schema](README.md)
