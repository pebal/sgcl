[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [text](README.md)

# sgcl::mixin::text\<D, CharT, Traits\>::as_slice

```cpp
slice<const CharT> as_slice() const;
```

Returns the characters as a [slice](../../slice/README.md) with their owner: the `as_slice()` of
[family::text](../../family/text.md), derived for a class that gives `as_string()` or `as_string_view()` and no
`as_slice()` of its own. A class's own `as_slice()` hides it ([string](../../string/as_slice.md): a slice of the
string's object; a slice: itself).

- Of a class with an own `as_string()` (a class that keeps a string, or builds its text for the call): the
  string's slice, which holds the string's object — a string the class keeps is shared, a string it builds is
  held by the slice and lives as long as it does.
- Of a class with `as_string_view()` alone (characters in memory of the object's own): a new string of the
  characters, which the slice holds, on every call.

## Parameters

None.

## Return value

A slice of the characters, which holds their owner.

## Complexity

What the class's `as_string()` costs (constant for a string it keeps); linear in the characters, one allocation,
for a view.

## Exceptions

What the class's `as_string()` throws; `length_error` when the characters of a view are more than a string's
`max_size()`.

## Notes

The slice is the piece to keep: a function that keeps text makes a `string_slice` of any member of the family
through this ([slice](../../slice/slice.md)), and a `slice<const byte>` of its bytes the same way, with the same
owner. For a class whose `as_slice()` is this derived one, the constructor of a slice from the class is explicit,
since it may build a string: `string_slice(c)`, never `string_slice s = c`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// as_string() alone: the slice is of the string built for the call, which
// the slice holds
class counter
: public mixin::text<counter> {
public:
    using families = sgcl::families<family::text>;

    explicit counter(int n) : _n(n) {}
    string as_string() const { return to_string(_n); }

private:
    int _n;
};

int main() {
    counter c(42);
    string_slice digits = c.as_slice();
    println("{} {} {}", digits, digits.owner() != nullptr, digits.size());
    string_slice again(c);  // the constructor of a slice from a member goes through as_slice(); explicit here
    println("{} {}", again == digits, again.owner().get() == digits.owner().get());
}
```

Output:

```text
42 true 2
true false
```

## See also

- [as_string](as_string.md): the other form of the contract, derived the same way
- [string: as_slice](../../string/as_slice.md), [slice: as_slice](../../slice/as_slice.md): the classes' own
- [family::text](../../family/text.md): the contract
- [sgcl::mixin::text\<D, CharT, Traits\>](README.md)
