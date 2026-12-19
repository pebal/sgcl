[sgcl](../../README.md) › [encoding](../README.md) › [asn1](README.md)

# sgcl::encoding::asn1::set

```cpp
static asn1 set(std::initializer_list<asn1> elements) noexcept;    // (1)
static asn1 set(const vector<asn1>& elements) noexcept;            // (2)
```

A SET of the elements in DER's order (X.690 §10.3, X.680 §8.6): a SET's components, whose tags all differ, by
their tags — the universal class first, then application, context-specific and private, each by its number. Elements
with a tag given twice, which no SET has, are a SET OF and go by their encodings, as [set_of](set_of.md) orders
them. An [asn1()](asn1.md) among them is left out.

1. Of a list written out.
2. Of a [vector](../../core/vector/README.md) made in a loop.

## Parameters

| Parameter | Description |
|---|---|
| `elements` | the elements inside, in any order |

## Return value

The element.

## Complexity

Linearithmic in the count of the elements; a comparison of two encodings linear in the shorter.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::asn1 tagged = encoding::asn1::implicit_tag(1, encoding::asn1::integer(7));
    encoding::asn1 version = encoding::asn1::explicit_tag(0, encoding::asn1::integer(5));
    encoding::asn1 s = encoding::asn1::set({tagged, version, encoding::asn1::boolean(true)});
    println(encoding::hex::encode(s.bytes()));
    print(s.to_string());
}
```

Output:

```text
310b0101ffa003020105810107
SET
  BOOLEAN true
  [0]
    INTEGER 5
  [1] (1 byte) 07
```

## See also

- [set_of](set_of.md): a SET OF, by the encodings
- [sequence](sequence.md): in the order given
- [sgcl::encoding::asn1](README.md)
