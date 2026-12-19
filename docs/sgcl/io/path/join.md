[sgcl](../../README.md) › [io](../README.md) › [path](README.md)

# sgcl::io::path::join

```cpp
template<class R>
    requires std::ranges::input_range<R>
          && std::convertible_to<std::ranges::range_reference_t<R>, const string&>
string join(const R& elements) noexcept(/* see below */);                             // (1)
string join(std::initializer_list<string> elements) noexcept;                         // (2)
template<class... S>
    requires ((std::is_convertible_v<const S&, string_view>
               && !std::is_same_v<S, std::nullptr_t>) && ...)
string join(string_view first, const S&... rest) noexcept(/* see below */);           // (3)
```

Joins the elements with the separator and [cleans](clean.md) the result, Go's `filepath.Join`. Empty elements are
skipped, and when every element is empty the result is empty (not `.`). An element may hold separators of its own:
`join("a", "b/../c")` is `a/c`.

1. The elements of a range of strings: a [vector](../../core/vector/README.md)`<string>`, an array, a list, or a view
   that makes its strings when read (a `views::transform`). `noexcept` when the range is contiguous and its elements
   are `string`s.
2. The elements of a braced list.
3. The elements as arguments, each read where it lies as a [string_view](../../core/aliases.md), which every text
   converts to: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its
   NUL. A text built per call, a document's node, gives its `.as_string()` at the call. `nullptr` as an element does
   not compile. `noexcept` when every element converts to a view without throwing, as every text of the library does.

## How it works

The elements are measured first, their bytes and one separator between two that are not empty; the string is made
once at that length, the elements are written into it and the path is cleaned where it lies, so the result is the
one string the call makes. (2) and (3) work so, and (1) over a range that holds its strings (a vector, an array, a
list), read twice: the second walk writes no more than the first measured. A range that makes its strings when read
(a `views::transform`), one that can be read only once, or one of texts that become strings is read once, each
element once, gathered into a buffer of the call and then made a string and cleaned, one more string when the
joined path is not clean.

## Parameters

| Parameter | Description |
|---|---|
| `elements` | the elements to join |
| `first`, `rest` | the elements to join, in order |

## Return value

The joined and cleaned path; an empty string when every element is empty.

## Complexity

Linear in the total length of the elements.

## Exceptions

- (1) None for a contiguous range of `string`s (a `vector<string>`, an array); for another range, what its iteration
  and the conversion of its elements to `const string&` throw.
- (2) None.
- (3) What the conversion of an element to a `string_view` throws; none for the texts of the library, whose
  conversions do not throw.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::path::join("/usr", "local", "bin"));
    println("{}", io::path::join("a", "", "b/../c"));
    println("{}", io::path::join({string("docs"), string("sgcl"), string("README.md")}));
    vector<string> parts = {"x", "y/", "z"};
    println("{}", io::path::join(parts));
    println("\"{}\"", io::path::join("", ""));
}
```

Output:

```text
/usr/local/bin
a/c
docs/sgcl/README.md
x/y/z
""
```

## See also

- [split](split.md), [dir](dir.md), [base](base.md): a path taken apart
- [under](under.md): a name from outside joined to a directory only when it stays inside
- [sgcl::io::path](README.md)
