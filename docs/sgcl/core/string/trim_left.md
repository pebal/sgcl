[sgcl](../../README.md) › [core](../README.md) › [string](README.md)

# sgcl::string::trim_left

```cpp
slice_type trim_left() const noexcept;                                     // (1)
slice_type trim_left(view_type chars) const noexcept;                      // (2)
template<size_t N>
slice_type trim_left(const CharT (&chars)[N]) const noexcept;              // (3)
slice_type trim_left(std::u32string_view set) const noexcept               // (4)
    requires (!std::same_as<CharT, char32_t>);
slice_type trim_left(std::same_as<std::nullptr_t> auto) const = delete;    // (5)
slice_type trim_left(std::integral auto) const = delete;                   // (6)
```

Returns the string without the white space, or the characters given, at the start, as a [slice](../slice/README.md) of
this string's object: nothing is copied.

1. Trims Unicode white space, [unicode::is_space](../unicode/README.md): the space, the tab, the newline and the rest of the
   C locale's six, and the no-break, the ideographic and the other spaces. In a `wstring`, a `u16string` and a
   `u32string` each unit is tested as a code point.
2. Trims the characters of `chars`, each a `CharT`: in UTF-8, bytes.
3. Trims the characters of an array, a literal, read up to its first NUL or its end, whichever comes first.
4. Trims the code points of `set`: `trim_left(U"«»")`, the string walked by code points (in a `u16string` a
   surrogate pair is one). For every string but a `u32string`, whose (2) takes code points.
5. Deleted: `trim_left(nullptr)` does not compile, which in a `u32string` (where no (4) stands beside (2) to make the
   call ambiguous) would otherwise reach (2) through a null `const CharT*` and be read as a C string.
6. Deleted: `trim_left(0)`, `trim_left(NULL)` and every other integer do not compile, as (5).

- (1–4) The whole of the string when there is nothing to trim, so a string made of the result is this string's object
  again ([constructor](string.md), 14); an empty slice without an owner, which keeps nothing alive, when every
  character is trimmed.

## Parameters

| Parameter | Description |
|---|---|
| `chars` | the characters to trim, as a set |
| `set` | the code points to trim, as a set |

## Return value

The characters of the string without them at its start: a slice that holds this string's object, the whole of it
when there were none, or an empty slice without an owner when nothing is left.

## Complexity

Linear in the number of characters trimmed, each looked up in `chars` or `set` (2–4); no allocation.

## Exceptions

None.

## Notes

The slice holds the whole of the string's object: a short result kept for long is made a string of its own,
`string(s.trim_left())`, whose object is no larger than its characters.

The characters of `chars` (2–3) are bytes in UTF-8, so a letter of more than one byte given there is a set of its
bytes, which may cut the first byte off another letter; the letters beyond ASCII are given as code points (4), as
on [trim](trim.md).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string line = "\t  indented  ";
    println("[{}]", line.trim_left());

    string number = "000120";
    println("[{}] {}", number.trim_left("0"), string(number.trim_left(" ")).object() == number.object());

    string quoted = "»«quote«";
    println("[{}]", quoted.trim_left(U"«»"));
    println("{}", string("   ").trim_left().empty());
}
```

Output:

```text
[indented  ]
[120] true
[quote«]
true
```

## See also

- [trim](trim.md): at both ends
- [trim_right](trim_right.md): at the end
- [trim_prefix](trim_prefix.md): without a prefix, once
- [sgcl::string](README.md)
