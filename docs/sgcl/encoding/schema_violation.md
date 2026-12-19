[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::schema_violation

```cpp
#include <sgcl/encoding/xml_schema.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct schema_violation {
        uint32_t line = 0;
        uint32_t column = 0;
        string path;
        string message;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::schema_violation` is one problem a [validation](xml_schema/validate.md) found: where — the line and
column of the text or stream validated, and the path of elements to it — and what the schema asks against what the
document holds.

## Member objects

| Object | Description |
|---|---|
| `line` | the line, from 1, in the text or stream validated; 0 for a tree |
| `column` | the column, from 1, in bytes; 0 for a tree |
| `path` | the elements to it, `"/Faktura/Fa/FaWiersz[3]/P_8B"`: `[n]` from the second sibling of a name on; at most its last 512 bytes, `"..."` before them |
| `message` | `"P_8B: '12,5' is not a valid xs:decimal"`: at most 512 bytes, a value in it cut at 64 characters |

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

    auto v = schema.validate(order).error()[0];
    println("{}:{} {}", v.line, v.column, v.path);
    println(v.message);
}
```

Output:

```text
2:25 /order/item
the attribute qty of item: '0' is under the minimum '1' (inclusive)
```

## See also

- [xml_schema::validate](xml_schema/validate.md)
- [sgcl::encoding](README.md)
