[sgcl](../../README.md) › [encoding](../README.md) › [asn1](README.md)

# sgcl::encoding::asn1::as_set

```cpp
optional<asn1> as_set() const noexcept;
```

The element read as a SET: a universal SET, or a constructed element of another class read as an implicitly tagged
SET, whose components are in DER's order of a SET (X.690 §10.3): by their tags ascending, the universal class first,
then application, context-specific and private, each class by its number (X.680 §8.6). A SET and a SET OF have one
tag, 17, and DER orders them differently; [parse](parse.md) cannot tell them apart and takes a SET's elements in any
order, as encoded, and the schema, which knows the kind, asks for it here: reading is lenient, this check strict,
and [set](set.md) writes DER's order. A component's own tag counts: a CHOICE's is the tag of the alternative it
holds. An element read as BER takes any order.

## Parameters

None.

## Return value

The element, or `nullopt` for components in another order (a tag twice among them), another type, a primitive or no
element.

## Complexity

Linear in the count of the components.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // [0] then [1]: a SET's order, not a SET OF's (a0 is past 81)
    vector<byte> wire = encoding::hex::decode("3108a003020105810107").value();
    encoding::asn1 element = encoding::asn1::parse(wire).value();
    println("{}", element.as_set().has_value());
    println("{}", element.as_set_of().has_value());
    // the same components under [0] IMPLICIT, in the other order
    vector<byte> swapped = encoding::hex::decode("a008810107a003020105").value();
    println("{}", encoding::asn1::parse(swapped).value().as_set().has_value());
}
```

Output:

```text
true
false
false
```

## See also

- [as_set_of](as_set_of.md): read as a SET OF
- [set](set.md): one made in a SET's order
- [parse](parse.md)
- [sgcl::encoding::asn1](README.md)
