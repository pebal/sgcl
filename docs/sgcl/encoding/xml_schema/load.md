[sgcl](../../README.md) › [encoding](../README.md) › [xml_schema](README.md)

# sgcl::encoding::xml_schema::load

```cpp
static expected<xml_schema, error> load(const io::fs& tree, const string& name,
                                        const schema_options& o = {});
```

A set compiled of the document of that name in the file tree, and of what it includes, imports and redefines,
found in the same tree (unless the options name another) relative to the document that names them.

## Parameters

| Parameter | Description |
|---|---|
| `tree` | the file tree ([io::fs](../../io/fs/README.md): a directory, a zip, files in memory) |
| `name` | the document's name in it |
| `o` | the bounds, a catalog ([schema_options](../schema_options.md)) |

## Return value

The set, or the [error](../error/README.md): the tree's for a file it cannot read, the errors of [parse](parse.md).

## Complexity

Linear in the documents for most schemas; at most 256 steps a byte.

## Exceptions

`std::logic_error` when `tree` is an empty fs (default-constructed), at the call.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.mkdir("xsd").value();
    tree.write_file("xsd/types.xsd", R"(<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema">
        <xs:simpleType name="Code"><xs:restriction base="xs:string">
          <xs:length value="3"/></xs:restriction></xs:simpleType></xs:schema>)").value();
    tree.write_file("xsd/main.xsd", R"(<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema">
        <xs:include schemaLocation="types.xsd"/>
        <xs:element name="currency" type="Code"/></xs:schema>)").value();
    auto schema = encoding::xml_schema::load(tree, "xsd/main.xsd").value();
    println(schema.validate(string("<currency>PLN</currency>")).has_value());
    println(schema.validate(string("<currency>zloty</currency>")).error()[0].message);
}
```

Output:

```text
true
the content of currency: 'zloty' has length 5, not 3
```

## See also

- [parse](parse.md)
- [schema_options](../schema_options.md)
- [sgcl::encoding::xml_schema](README.md)
