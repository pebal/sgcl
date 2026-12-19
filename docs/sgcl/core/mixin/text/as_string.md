[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [text](README.md)

# sgcl::mixin::text\<D, CharT, Traits\>::as_string

```cpp
basic_string<CharT, Traits> as_string() const;
```

Returns the characters as a [string](../../string/README.md): the `as_string()` of
[family::text](../../family/text.md), derived for a class that gives `as_slice()` or `as_string_view()` and no
`as_string()` of its own. A class's own `as_string()` hides it ([string](../../string/as_string.md): the string
itself; a class that builds its text: the string it builds).

- Of a class with an own `as_slice()` (a text slice, a class that keeps a piece of a string): a string of the
  slice — the same object, no copy, when the slice is the whole of a string, at any length; a new string of the
  characters otherwise.
- Of a class with `as_string_view()` alone (characters in memory of the object's own): a new string of the
  characters, a copy.

## Parameters

None.

## Return value

A string of the characters.

## Complexity

Constant for a slice that is the whole of a string; linear in the characters otherwise, one allocation, none for
an empty text.

## Exceptions

`length_error` when the characters are more than a string's `max_size()`; what the class's `as_slice()` throws,
none for the classes of the library.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Characters in a buffer of the object's own, given as a view: as_string()
// is derived, a copy
class name
: public mixin::text<name> {
public:
    using families = sgcl::families<family::text>;

    explicit name(string_view s) { s.copy(_chars, sizeof _chars - 1); }
    string_view as_string_view() const noexcept { return _chars; }

private:
    char _chars[16] = {};
};

int main() {
    string s = "hello world";
    string whole = s.as_slice().as_string(), piece = s.as_slice(6).as_string();
    println("{} {} {}", whole.object() == s.object(), piece, piece.object() == s.object());
    name host("example.com");
    string kept = host.as_string();
    println("{} {}", kept, kept.size());
}
```

Output:

```text
true world false
example.com 11
```

## See also

- [as_slice](as_slice.md): the other form of the contract, derived the same way
- [string: as_string](../../string/as_string.md): a string's own, the string itself
- [family::text](../../family/text.md): the contract
- [sgcl::mixin::text\<D, CharT, Traits\>](README.md)
