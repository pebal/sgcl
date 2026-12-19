[sgcl](../../README.md) › [txt](../README.md) › [transliterator](README.md)

# sgcl::txt::transliterator::inverse

```cpp
transliterator inverse() const;
```

The transform the other way, where its rules or its ID define one: `Latin-Cyrillic` of `Cyrillic-Latin`, a compound's
steps backward each by its inverse, a program's rules read backward (their `<` and `<>` rules, the inverse of each
step). Where none is defined ([has_inverse](has_inverse.md)), the identity.

## Parameters

None.

## Return value

The inverse.

## Complexity

Constant: it is compiled with the transform.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::transliterator t("Cyrillic-Latin");
    string latin = t.transform("Щука").value();
    println("{} {} {}", latin, t.inverse().id(), t.inverse().transform(latin).value());
    return 0;
}
```

Output:

```text
Ŝuka Latin-Cyrillic Щука
```

## See also

- [has_inverse](has_inverse.md)
- [transliterator](README.md)
