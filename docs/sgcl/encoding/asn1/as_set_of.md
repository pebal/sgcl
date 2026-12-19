[sgcl](../../README.md) › [encoding](../README.md) › [asn1](README.md)

# sgcl::encoding::asn1::as_set_of

```cpp
optional<asn1> as_set_of() const noexcept;
```

The element read as a SET OF: a universal SET, or a constructed element of another class read as an implicitly
tagged SET OF, whose elements are in DER's order of a SET OF (X.690 §11.6): by their encodings ascending, compared as
octet strings with the shorter padded with zeros, equal ones side by side. A SET and a SET OF have one tag, 17, and
DER orders them differently; [parse](parse.md) cannot tell them apart and takes a SET's elements in any order, as
encoded, and the schema, which knows the kind, asks for it here: reading is lenient, this check strict, and
[set_of](set_of.md) writes DER's order. An element read as BER takes any order.

## Parameters

None.

## Return value

The element, or `nullopt` for elements in another order, another type, a primitive or no element.

## Complexity

Linear in the size of the elements.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // 80.., 82.., a1..: ascending encodings; their tags [0], [2], [1] are not a SET's order
    vector<byte> wire = encoding::hex::decode("310a800101820101a1020500").value();
    encoding::asn1 element = encoding::asn1::parse(wire).value();
    println("{}", element.as_set_of().has_value());
    println("{}", element.as_set().has_value());
    // what set_of makes is in its order
    encoding::asn1 made = encoding::asn1::set_of({encoding::asn1::integer(300),
                                                  encoding::asn1::integer(2)});
    println("{}", made.as_set_of().has_value());
}
```

Output:

```text
true
false
true
```

## See also

- [as_set](as_set.md): read as a SET
- [set_of](set_of.md): one made in a SET OF's order
- [parse](parse.md)
- [sgcl::encoding::asn1](README.md)
