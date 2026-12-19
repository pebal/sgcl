[sgcl](../../README.md) › [core](../README.md) › [string](README.md)

# sgcl::string::as_string

```cpp
basic_string as_string() const noexcept;
```

Returns the string itself: a copy of the word, the same object. It is the `as_string()` of
[family::text](../family/text.md), the form by which a function over any text asks for it as a string — a string
answers with itself at the cost of a word, a text slice with the string it is a piece of (the same object when it
is the whole of one), a class of the program with the string it keeps or builds — so that generic code over the
family asks one question of a string, a slice and a class alike.

## Parameters

None.

## Return value

The string, the same object.

## Complexity

Constant: one word.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any text of the library or the program, kept as a string: a string's own
// object, a slice of the whole of a string the same object, else a copy
string keep(const req::declares<family::text> auto& t) {
    return t.as_string();
}

int main() {
    string s = "hello world";
    string kept = keep(s), whole = keep(s.as_slice()), piece = keep(s.as_slice(6));
    println("{} {} {}", kept.object() == s.object(), whole.object() == s.object(),
            piece.object() == s.object());
    println("{} {}", s.as_string(), piece);
}
```

Output:

```text
true true false
hello world world
```

## See also

- [as_slice, operator slice_type](as_slice.md): the characters as a slice that holds the object
- [as_string_view](as_string_view.md): the characters as a view
- [family::text](../family/text.md): the contract this answers
- [sgcl::string](README.md)
