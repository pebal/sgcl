[sgcl](../../README.md) › [encoding](../README.md) › [asn1](README.md)

# sgcl::encoding::asn1::set_of

```cpp
static asn1 set_of(std::initializer_list<asn1> elements) noexcept;    // (1)
static asn1 set_of(const vector<asn1>& elements) noexcept;            // (2)
```

A SET OF the elements in DER's order (X.690 §11.6): by their encodings compared as octet strings, the shorter padded
with zero octets at its end, whatever their tags (a SET OF a CHOICE) — what Go's `Marshal` writes of a SET OF, and
what a signature over X.509's attributes and CMS's signed attributes is computed on. An [asn1()](asn1.md) among them
is left out.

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
    encoding::asn1 numbers = encoding::asn1::set_of({encoding::asn1::integer(300),
                                                     encoding::asn1::integer(2),
                                                     encoding::asn1::integer(-1)});
    print(numbers.to_string());

    // a SET OF a CHOICE: 81 comes before a0, whatever the tags
    encoding::asn1 tagged = encoding::asn1::implicit_tag(1, encoding::asn1::integer(7));
    encoding::asn1 version = encoding::asn1::explicit_tag(0, encoding::asn1::integer(5));
    print(encoding::asn1::set_of({version, tagged}).to_string());
}
```

Output:

```text
SET
  INTEGER 2
  INTEGER -1
  INTEGER 300
SET
  [1] (1 byte) 07
  [0]
    INTEGER 5
```

## See also

- [set](set.md): a SET, by the tags
- [sequence](sequence.md): in the order given
- [sgcl::encoding::asn1](README.md)
