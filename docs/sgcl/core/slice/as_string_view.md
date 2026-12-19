[sgcl](../../README.md) › [core](../README.md) › [slice](README.md)

# sgcl::slice\<T\>::as_string_view

```cpp
view_type as_string_view() const noexcept;
```

Returns the characters of a slice of characters as its `view_type`, `std::basic_string_view<CharT>` for a slice of
`CharT` ([member types](README.md#member-types)), the standard's view under the library's name
([string_view](../aliases.md) for a `string_slice`): `data()` and `size()`, nothing copied and the owner left behind.
It is the optional `as_string_view()` of [family::text](../family/text.md), the view of characters that live as long
as the object: [mixin::text](../mixin/text/README.md) reads a text slice through it for every operation of the read
side, so `find`, `starts_with` and the comparisons cost no copy of the slice. Takes part only for a slice of a
character type (`char`, `char8_t`, `char16_t`, `char32_t`, `wchar_t`), `const` or not.

## Parameters

None.

## Return value

A view of the characters.

## Complexity

Constant.

## Exceptions

None.

## Notes

The view holds nothing: it is valid while the slice, or another holder of the owner, lives. The slice itself is
what is kept.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <type_traits>

using namespace sgcl;

int main() {
    string line = "key = value";
    string_slice value = line.as_slice(6);
    string_view v = value.as_string_view();
    println("{} {} {}", v, v.size(), v.data() == line.data() + 6);
    println("{}", std::is_same_v<decltype(slice<const char16_t>().as_string_view()), std::u16string_view>);
}
```

Output:

```text
value 5 true
true
```

## See also

- [as_span](as_span.md): the bytes of the characters
- [as_string_view, operator view_type](../mixin/text/as_string_view.md): the provider's form, which this one hides, and the conversion
- [string_view](../aliases.md): the view
- [sgcl::slice\<T\>](README.md)
