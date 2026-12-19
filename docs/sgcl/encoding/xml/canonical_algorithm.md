[sgcl](../../README.md) › [encoding](../README.md) › [xml](README.md)

# sgcl::encoding::xml::canonical_algorithm

```cpp
static optional<canonical_options> canonical_algorithm(string_view uri) noexcept;
```

The [options](../xml-canonical_options.md) of a canonicalization algorithm by the URI XML Signature names it with in
`CanonicalizationMethod` and `Transform`: `http://www.w3.org/TR/2001/REC-xml-c14n-20010315`,
`http://www.w3.org/2006/12/xml-c14n11`, `http://www.w3.org/2001/10/xml-exc-c14n#`, and each with `#WithComments`.

## Parameters

| Parameter | Description |
|---|---|
| `uri` | the algorithm's URI |

## Return value

The options of the method, comments kept or not, nothing else set; `nullopt` for another URI.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto o = encoding::xml::canonical_algorithm("http://www.w3.org/2001/10/xml-exc-c14n#WithComments");
    println("{} {}", o->method == encoding::xml::canonical_method::exclusive, o->comments);
    println(encoding::xml::canonical_algorithm("urn:other").has_value());
}
```

Output:

```text
true true
false
```

## See also

- [canonical, canonicalize](canonical.md)
- [sgcl::encoding::xml](README.md)
