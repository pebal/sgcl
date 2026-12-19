[sgcl](../../README.md) › [encoding](../README.md) › [xml_schema](README.md)

# sgcl::encoding::xml_schema::parse

```cpp
static expected<xml_schema, error> parse(string_view text, const schema_options& o = {});
```

A set compiled of one schema document's text, with what it includes, imports and redefines through the options'
file tree ([schema_options](../schema_options.md)`::resolve`); with none, an import of a namespace the set does not
declare declares nothing, and an include or a redefine is refused.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the schema document |
| `o` | where the documents it names are found, the bounds ([schema_options](../schema_options.md)) |

## Return value

The set, or the [error](../error/README.md) that names why it was refused: a document that is no XML or no schema, a
reference to nothing, a restriction its base does not allow, a content model that breaks Unique Particle Attribution,
a bound passed.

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
    auto age = encoding::xml_schema::parse(R"(
        <xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema">
          <xs:element name="age"><xs:simpleType><xs:restriction base="xs:int">
            <xs:minInclusive value="0"/><xs:maxInclusive value="150"/>
          </xs:restriction></xs:simpleType></xs:element>
        </xs:schema>)");
    println(age->validate(string("<age>200</age>")).error()[0].message);
    println(encoding::xml_schema::parse(R"(<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema">
        <xs:element name="a" type="Missing"/></xs:schema>)").error().message());
}
```

Output:

```text
the content of age: '200' is over the maximum '150' (inclusive)
the type Missing is not declared in the schema
```

## See also

- [load](load.md)
- [parse_all](parse_all.md)
- [sgcl::encoding::xml_schema](README.md)
