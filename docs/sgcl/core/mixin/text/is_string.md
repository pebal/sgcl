[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [text](README.md)

# sgcl::mixin::text\<D, CharT, Traits\>::is_string

```cpp
constexpr bool is_string() const noexcept;
```

Returns `true`: the object's text is a string value of its own, not the text of a value of another kind. It is the
optional `is_string()` of [family::text](../../family/text.md), which the provider answers for every class that
derives it — a string, a text slice, a class of the program whose text is its own. A class whose `as_string()`
converts a value of another kind to text (a document node, whose `as_string()` gives `"8080"` for a number and
`"true"` for a boolean) defines an `is_string()` of its own, which answers by the kind of the value, and hides this
one; a function over the family asks it before it treats a text as one.

It does not mean "the object is a `string`": a slice answers `true`.

## Parameters

None.

## Return value

`true`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// A text whose characters may stand for a number: is_string() of its own
// says whether they are a string value
class field
: public mixin::text<field> {
public:
    using families = sgcl::families<family::text>;

    explicit field(string text, bool quoted) : _text(text), _quoted(quoted) {}
    string as_string() const noexcept { return _text; }
    bool is_string() const noexcept { return _quoted; }

private:
    string _text;
    bool _quoted;
};

int main() {
    string s = "8080";
    field quoted("8080", true), number("8080", false);
    println("{} {} {} {}", s.is_string(), s.as_slice().is_string(), quoted.is_string(),
            number.is_string());
    println("{}", number == quoted);  // the same characters, whatever they stand for
}
```

Output:

```text
true true true false
true
```

## See also

- [as_string](as_string.md): the text as a string, whatever the kind of the value
- [family::text](../../family/text.md): the contract
- [sgcl::mixin::text\<D, CharT, Traits\>](README.md)
