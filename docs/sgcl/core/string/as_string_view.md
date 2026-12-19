[sgcl](../../README.md) › [core](../README.md) › [string](README.md)

# sgcl::string::as_string_view

```cpp
view_type as_string_view() const noexcept;
```

Returns the characters as a `basic_string_view<CharT, Traits>`, the standard's view under the library's name
([string_view](../aliases.md) for a `string`): `data()` and `size()`, nothing copied. It is the optional
`as_string_view()` of [family::text](../family/text.md), the view of characters that live as long as the object:
[mixin::text](../mixin/text/README.md) reads the string through it for every operation of the read side, so
`find`, `starts_with` and the comparisons cost no copy, and a function that keeps text copies from it once. The
provider's [as_string_view](../mixin/text/as_string_view.md), for a class with an own slice, is hidden by this one,
and the implicit conversion to a `string_view` reads the characters through it.

## Parameters

None.

## Return value

A view of the characters.

## Complexity

Constant.

## Exceptions

None.

## Notes

The view holds nothing: it is valid while some string holds the object, and one taken from a temporary dangles as
it would from a `std::string`. What is kept past the call is the string, or a [slice](as_slice.md) of it.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Reads any text whose characters are stable, through the view the family
// names: a string, a text slice, a class of the program with one
size_t indent(const req::declares<family::text> auto& t) {
    string_view v = t.as_string_view();
    return v.find_first_not_of(' ');
}

int main() {
    string s = "  indented";
    println("{} {}", indent(s), indent(s.as_slice(1)));
    println("{} {}", s.as_string_view().size(), s.as_string_view().data() == s.data());
}
```

Output:

```text
2 1
10 true
```

## See also

- [as_string_view, operator view_type](../mixin/text/as_string_view.md): the provider's form, which this one hides, and the conversion
- [as_slice, operator slice_type](as_slice.md): the characters as a slice that holds the object
- [string_view](../aliases.md): the view
- [sgcl::string](README.md)
