[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::xml_schema

```cpp
#include <sgcl/encoding/xml_schema.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class xml_schema;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::xml_schema` is a set of [XML Schema 1.0](https://www.w3.org/TR/xmlschema-1/) documents (W3C,
Second Edition: Part 1 Structures, Part 2 Datatypes) compiled once — their includes, imports and redefinitions found
through a file tree, every reference resolved, every content model made an automaton with a counter for each
repetition, every pattern a [txt::regex](../../txt/regex/README.md) — then any number of documents
[validated](validate.md) against it, from any number of threads, as an [xml](../xml/README.md) tree, as text or as a
stream read once. A validation gives every problem it found, each with its line, column and path. It also hands the
compiled model to tools ([elements](elements.md), [type](type.md)): a form generator, a WSDL's types. Go's standard
library has none; libxml2's `xmllint --schema` validates the same documents.

## Rules

- **The schema**: the 44 built-in types; simple types by restriction, list and union with every facet and the
  checks of a restriction against its base; complex types of sequence, choice and all, mixed, empty and simple
  content (extension and restriction, with facets and attributes); attribute groups and wildcards; `abstract`,
  `block` and `final`; substitution groups; `xsi:type` and `xsi:nil`; `default` and `fixed`; identity constraints
  (`unique`, `key`, `keyref`) with their restricted XPath. Unique Particle Attribution and Element Declarations
  Consistent are checked when the set is compiled.
- **Where documents come from**: [schema_options](../schema_options.md)`::resolve`, a file tree, and `locations`, a
  catalog of namespaces; a location relative to the document that names it, never above the tree's root, never
  absolute, never fetched from a network (an import of a network location is an import of its namespace alone).
  `xsi:schemaLocation` in a document validated is a hint and not read: the document is validated against the set
  given. The `xml:` attributes are built in; a copy of `xml.xsd` in the set declares them instead.
- **What compile refuses**: a document that is no schema, a reference to nothing, a restriction its base does not
  allow, a list whose item type is a list or has a list among a union's members at any depth, an ambiguous content
  model, and a set past its bounds, named: 256 documents, 2^20 components, content models nested 256 deep,
  derivation chains of 256 steps, unions inside unions 32 deep, a union whose value would take more than 65 536
  member checks, tables past twice the schema's bytes and 64 Ki entries, work past 256 steps a byte (2^20 at least),
  patterns past 32 bytes a schema byte (4 MB at least).
- **Values**: `fixed` values of elements and attributes compared as values (`1.50` is the decimal `1.5`); a
  `fixed` element of mixed content has no element children; an enumeration compares values, not spellings.
- **White space**: text and a stream give the validator every character; a tree read with the
  [xml](../xml/README.md)'s default options has dropped white space beside a processing instruction, so read it with
  `keep_whitespace` for the same verdict as its text.
- **Known limits**: Particle Valid (Restriction) (3.9.6) is not checked, a complex content restriction's model taken as
  it is written; schema documents are not checked against the schema for schemas for unqualified attributes it does not
  know (XSD 1.1's are passed over); five or more repetitions of a finite maximum nested in one another (four
  when a minimum is above 1) may stop at the work budget (below).

## How it works

Compiling flattens the documents by an explicit stack and resolves the components in their bases' order, so nothing
recurses on the schema's data. A content model is a table with a counter a repetition: `maxOccurs` is a bound
compared, never a copy of its particle, so `maxOccurs="4294967295"` costs one counter; each group has an index of
its children by name, searched in O(log n). A union's members are flattened (each type once, tried once a value), an
enumeration is a sorted table of values searched in O(log n), and a pattern is translated from XSD's dialect into a
[txt::regex](../../txt/regex/README.md) once for each different text, matched whole in linear time. The compiled set
is managed memory, as the set's state is (the types, the declarations, the particles and their tables, the facets,
the names and the indexes of the names), so the collector's trigger counts a set let go of until it is collected.
What stays plain is the working form of a bound's and a fixed value's value, which a validation makes for each value
it checks: its texts past a `std::string`'s short form (22 characters with libc++) and a list's items, about 96 bytes
a unit of a schema whose every unit has a bound and a fixed value, freed with the set's collection; and each
pattern's program, as a `txt::regex` keeps it. A name is a string of the library, which has no short form where a
`std::string` holds a short name inside itself: a compile takes 4 to 7 % longer than with plain names (20 units of
8.8 KB: 176 to 180 µs against 166 to 167), once a set, and a validation is not slowed.

One validator serves a tree, a text and a stream, with the same violations. It holds the open elements (a frame
each, the matcher's frames, the namespaces in scope), the identity constraints' tables (about 110 bytes a key) and
the IDs and unresolved IDREFs; a stream holds only the bytes not yet passed, so a document of any length takes the
same memory but for its depth and its keys. Where repetitions inside repetitions can split their counts, the
matcher follows boxes of count ranges, reduced exactly as the elements come, at most 16 384 ranges (256 KB). The work
a document makes beyond reading it — identity matching, patterns, union tries, enumeration searches, the boxes — is
held to 64 steps a byte and 1024 an element over 2^20; past it, or past the ranges, the validation stops with a
violation that says so, which is no verdict on the document.

## Member types

| Type | Definition |
|---|---|
| `error` | [encoding::error](../error/README.md) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](xml_schema.md) | the empty set, or a schema written in the program |
| [parse](parse.md) | a set of one schema document's text (static) |
| [load](load.md) | a set of a document in a file tree (static) |
| [parse_all](parse_all.md) | a set of documents given together (static) |
| [validate](validate.md) | a tree, a text or a stream validated |

#### The model

| Function | Description |
|---|---|
| [elements](elements.md) | the global element declarations |
| [type](type.md) | a named type |
| [target_namespace](target_namespace.md) | the first document's target namespace |

## Complexity

Compiling is linear in the schema's documents for most schemas, bounded by 256 steps a byte for any; validating is
linear in the document, bounded by 64 steps a byte and 1024 an element.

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

    auto verdict = schema.validate(order);
    for (const auto& v : verdict.error()) {
        println("{}:{} {}: {}", v.line, v.column, v.path, v.message);
    }
}
```

Output:

```text
2:25 /order/item: the attribute qty of item: '0' is under the minimum '1' (inclusive)
2:51 /order/item[2]: the attribute sku of item: 'ab' does not match the pattern of {urn:shop}Sku
2:67 /order/note: the element {urn:shop}note is not allowed here: no more elements are allowed here
```

## See also

- [schema_violation](../schema_violation.md), [schema_options](../schema_options.md), [validate_options](../validate_options.md)
- [xml](../xml/README.md), [json_schema](../json_schema/README.md)
- [sgcl::encoding](../README.md)
