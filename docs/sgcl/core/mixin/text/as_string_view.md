[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [text](README.md)

# sgcl::mixin::text\<D, CharT, Traits\>::as_string_view, operator view_type

```cpp
view_type as_string_view() const noexcept;    // (1)
operator view_type() const noexcept;          // (2)
```

Returns the characters as a `basic_string_view<CharT, Traits>`, the standard's `std::basic_string_view` under the
library's name ([string_view](../../aliases.md) for `char`): a view over the class's own `as_slice()`, nothing
copied; a class with an `as_string_view()` of its own has that one in place of (1), and (2) reads it. What the
algorithms of the provider run on, what a function that only reads a text takes, and what a `std` interface takes.
Both exist only over stable characters — a class with `as_string_view()`, or with an `as_slice()` of its own —
since a view must outlive the call: a text built on each call (`as_string()` alone) has no `as_string_view()` and
converts to no view; a function that reads it takes [as_string](as_string.md) or [str](str.md), a copy.

1. The view, by name.
2. The same view, by an implicit conversion: a string or a text slice is passed where a `string_view` is expected,
   with nothing written.

## Parameters

None.

## Return value

A view of the characters.

## Complexity

Constant.

## Exceptions

None.

## Notes

The view holds nothing: it is valid while some string or slice holds the characters, and one taken from a
temporary dangles as it would from a `std::string`. A [slice](../../slice/README.md) of the text holds its object, and is
the piece to keep. A string and a text slice have an [as_string_view](../../string/as_string_view.md) of their
own, the optional member of [family::text](../../family/text.md), which hides (1).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// a function that only reads the text: it takes a string_view
static size_t occurrences(string_view text, char c) {
    size_t n = 0;
    for (char x : text) {
        n += x == c;
    }
    return n;
}

// as_slice() alone: the characters of a string the object keeps are stable, so
// the provider gives as_string_view() and the conversion to a view
class token
: public mixin::text<token> {
public:
    using families = sgcl::families<family::text>;

    explicit token(string_slice text) : _text(text) {}
    string_slice as_slice() const noexcept { return _text; }

private:
    string_slice _text;
};

int main() {
    string s = "hello, world";
    token t(s.as_slice());
    string_view whole = t.as_string_view();
    println("{} {} {}", whole.size(), whole.substr(7), whole.data() == s.data());
    println("{} {}", occurrences(t, 'o'), occurrences(s, 'o'));
    println("{}", occurrences(s.as_slice(7), 'o'));
}
```

Output:

```text
12 world true
2 2
1
```

## See also

- [str](str.md): the characters as a `std::basic_string`, a copy
- [slice](../../slice/README.md): a piece of the text that holds it
- [sgcl::mixin::text\<D, CharT, Traits\>](README.md)
