[sgcl](../../README.md) › [encoding](../README.md) › [xml_schema](README.md)

# sgcl::encoding::xml_schema::parse_all

```cpp
static expected<xml_schema, error> parse_all(const vector<string>& texts,
                                             const schema_options& o = {});
```

A set compiled of documents given together: an import of a namespace one of them declares needs no location, so a
set of several namespaces is given as its documents with no file tree.

## Parameters

| Parameter | Description |
|---|---|
| `texts` | the schema documents |
| `o` | where other documents are found, the bounds ([schema_options](../schema_options.md)) |

## Return value

The set, or the [error](../error/README.md) of [parse](parse.md).

## Complexity

Linear in the documents for most schemas; at most 256 steps a byte.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<string> texts = {
        R"(<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema"
                      targetNamespace="urn:a" xmlns:b="urn:b">
             <xs:import namespace="urn:b"/>
             <xs:element name="box"><xs:complexType><xs:sequence>
               <xs:element ref="b:label"/></xs:sequence></xs:complexType></xs:element>
           </xs:schema>)",
        R"(<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema" targetNamespace="urn:b">
             <xs:element name="label" type="xs:token"/></xs:schema>)"};
    auto schema = encoding::xml_schema::parse_all(texts).value();
    string box = R"(<a:box xmlns:a="urn:a"><b:label xmlns:b="urn:b">x</b:label></a:box>)";
    println(schema.validate(box).has_value());
}
```

Output:

```text
true
```

## See also

- [parse](parse.md)
- [sgcl::encoding::xml_schema](README.md)
