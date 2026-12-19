[sgcl](../../README.md) › [txt](../README.md) › [collated_matches](README.md)

# sgcl::txt::collated_matches::text

```cpp
string_slice text() const noexcept;
```

Returns the text the range walks, the slice the range holds with the object its bytes lie in: the elements are
slices of it and the positions of the iterator are bytes of it. A slice given to the constructor is this slice, the
same object and the same bytes, nothing copied; a string is a slice of all of it; a literal, a pointer or a
`std::string` is a slice of the string made of it at the call.

## Parameters

None.

## Return value

The text; an empty slice for a range made by the default constructor.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::collator primary{txt::strength::primary};
    string line = "#7 Résumé";
    txt::collated_searcher resume(primary, "resume");
    txt::collated_matches matches(primary, line.as_slice(3), resume);
    println("[{}] {}", matches.text(), matches.begin().pos());
}
```

Output:

```text
[Résumé] 0
```

## See also

- [pattern](pattern.md): the pattern
- [sgcl::txt::collated_matches](README.md)
