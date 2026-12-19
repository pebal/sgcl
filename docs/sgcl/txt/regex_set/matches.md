[sgcl](../../README.md) › [txt](../README.md) › [regex_set](README.md)

# sgcl::txt::regex_set::matches

```cpp
vector<size_t> matches(string_view text) const noexcept;
```

The indices of the patterns with a match anywhere in the text, ascending: a pattern is in the list when its
[regex](../regex/README.md) alone would [contain](../regex/contains.md) a match. One walk over the text answers for
all of them, and it ends early when every pattern has matched.

The text is only read, so it is taken as a [string_view](../../core/aliases.md), the standard's view, and read where
it lies: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL. A
null pointer and an array without a NUL are not texts here, as for `std::string_view`. A string or a slice passed
costs no barrier at the call: its data and size are read.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 (a byte that is not is a code point of its own, as for a regex) |

## Return value

The indices, empty when no pattern matches.

## Complexity

Linear in the length of the text times the length of all the patterns' programs.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex_set s{"\\d+", "[a-z]+", "^x", "y$"};
    println("{} {} {}", s.matches("x1"), s.matches("12y"), s.matches(""));
}
```

Output:

```text
[0, 1, 2] [0, 1, 3] []
```

## See also

- [contains](contains.md): whether any pattern matches
- [regex::find](../regex/find.md): where one pattern matches
- [sgcl::txt::regex_set](README.md)
