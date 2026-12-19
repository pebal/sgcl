[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::regex::full_match

```cpp
bool full_match(string_view text) const;
```

Checks whether the whole text is a match, its first byte to its last: the question of Python's `re.fullmatch` and
of `std::regex_match`. Go's `MatchString` searches, which is [contains](contains.md) here.

The text is only read, so it is taken as a [string_view](../../core/aliases.md), the standard's view, and read where
it lies: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL. A
null pointer and an array without a NUL are not texts here, as for `std::string_view`. A string or a slice passed
costs no barrier at the call: its data and size are read.

It is not [find](find.md) with the ends compared afterwards: a search stops at the match a backtracking engine
would have preferred, which may be the shorter one, and the question here is whether the longer one exists at all.
`a|ab` matches the whole of `"ab"`, although `find` gives `a`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |

## Return value

`true` when the pattern matches the whole text, `false` otherwise.

## Complexity

Linear in the length of the text times the length of the pattern.

## Exceptions

`std::logic_error` on an empty regex (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex code("\\d{2}-\\d{3}");
    println("{} {}", code.full_match("00-950"), code.full_match("kod 00-950"));

    txt::regex either("a|ab");
    println("{} {}", either.full_match("ab"), either.find("ab")->text());
}
```

Output:

```text
true false
true a
```

## See also

- [contains](contains.md): whether the pattern matches somewhere in the text
- [find](find.md): the first match
- [sgcl::txt::regex](README.md)
