[sgcl](../../README.md) › [encoding](../README.md) › [xml_schema](README.md)

# sgcl::encoding::xml_schema::validate

```cpp
expected<void, vector<schema_violation>> validate(const xml& document,                      // (1)
                                                  const validate_options& o = {}) const;
expected<void, vector<schema_violation>> validate(const string& text,                       // (2)
                                                  const validate_options& o = {}) const;
expected<void, vector<schema_violation>> validate(const io::reader& in,                     // (3)
                                                  const validate_options& o = {}) const;
```

A document validated against the set: nothing when it is valid, else every problem found, in the document's order,
each a [schema_violation](../schema_violation.md) with where and why. At most
[validate_options](../validate_options.md)`::max_violations` of them are kept (0 acts as 1); the one past them stops
the validation and is a last violation of its own, at its place, saying so: `the validation stopped: 3 violations
against max_violations 2`.

1. A tree ([xml](../xml/README.md)); a violation's line and column are 0. A tree's characters are as it was read:
   one read with default options has dropped white space beside a processing instruction (`' <?p?>5'` of a type of
   `length` 1 is `'5'` there), so read it with `keep_whitespace` for the text's verdict.
2. A text, read as it is validated; a text that is no well-formed XML is a violation where it stops.
3. A stream read once, as its bytes come, holding only those not yet passed.

The same document gives the same violations by (1), (2) and (3), but for the tree's place and the white space above.
The depth too is one bound for all three: `max_depth` is honoured above the 512 levels an
[xml::reader](../xml-reader/README.md) takes by default, the text and the stream read as deep as it allows, and an
element nested deeper is the validation's own violation, `elements nested deeper than 1000
(validate_options::max_depth)`, by (1), (2) and (3) alike, never a text that is "not well-formed". `UINT32_MAX` sets no
bound.

## How it works

The tree is walked by an explicit stack; the text and the stream are read by [xml::reader](../xml-reader/README.md),
a token at a time, so no document's depth reaches the thread's stack and a stream is never held whole. The stream of
(3) is read through a tap that counts the lines and columns of its bytes and hands the reader's memory on to the
stream: over a stream that has `async_read` alone, directly or through one of io's wrappers, the tap passes that
`async_read` on, so the reader's refill is the stream's `async_read` on the reader's own buffer, waited for, with no
block of io's [bounce](../../io/reader/read.md#how-it-works) a read. Each element
moves the content model's counters and looks its name up in its group's index (O(log n)); a value is checked against
its type's facets with no scan of the schema (an enumeration by binary search, a pattern by its compiled program).
Memory is the open elements' frames, the identity constraints' keys (about 110 bytes each) and the IDs; nothing per
element closed is kept. A violation's message is made only when there is one.

## Parameters

| Parameter | Description |
|---|---|
| `document` | the tree |
| `text` | the document's text |
| `in` | the stream |
| `o` | the bounds ([validate_options](../validate_options.md)) |

## Return value

Nothing, or the violations. A validation stopped by a bound (`max_violations`, `max_depth`, the work budget, the
ranges of split counts) ends with a violation that says so, which is no verdict on the rest.

## Complexity

Linear in the document for most schemas; at most 64 steps a byte and 1024 an element over 2^20, past which it stops.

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

    string order = R"(<order xmlns="urn:shop" id="o1">
                        <item sku="AB-1" qty="0"/><item sku="ab"/><note/></order>)";

    auto first = schema.validate(order, {.max_violations = 2});
    for (const auto& v : first.error()) {
        println("{} | {}", v.path, v.message);
    }
    io::buffer stream(R"(<order xmlns="urn:shop" id="o2"><item sku="XY-7"/></order>)");
    println(schema.validate(stream).has_value());
    auto tree = encoding::xml::parse(order).value();
    println(schema.validate(tree).error().size());
}
```

Output:

```text
/order/item | the attribute qty of item: '0' is under the minimum '1' (inclusive)
/order/item[2] | the attribute sku of item: 'ab' does not match the pattern of {urn:shop}Sku
/order/note | the validation stopped: 3 violations against max_violations 2
true
3
```

## See also

- [schema_violation](../schema_violation.md)
- [validate_options](../validate_options.md)
- [sgcl::encoding::xml_schema](README.md)
