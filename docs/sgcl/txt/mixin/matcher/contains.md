[sgcl](../../../README.md) › [txt](../../README.md) › [mixin](../README.md) › [matcher](README.md)

# sgcl::txt::mixin::matcher\<D\>::contains

```cpp
template<class E = D>
requires std::same_as<E, D>
bool contains(string_view text) const noexcept(/* where the class's find is */);
```

Checks whether the pattern, or one of the patterns, occurs in the text: the class's `find(text)` from the start has
a value — [multi_searcher::find](../../multi_searcher/find.md) (the walk ends at the first occurrence),
[fold_searcher::find](../../fold_searcher/find.md) (without regard to case, or for a `normalized_searcher` to the
way the text was written). It is the `contains` of `multi_searcher`, `fold_searcher` and `normalized_searcher`;
[searcher](../../searcher/contains.md), [regex](../../regex/contains.md) and
[regex_set](../../regex_set/contains.md) declare their own, which hides this one.

The text is only read, so it is taken as a [string_view](../../../core/aliases.md), the standard's view, and read
where it lies: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its
NUL. A null pointer and an array without a NUL are not texts here, as for `std::string_view`. A string or a slice
passed costs no barrier at the call: its data and size are read.

A template over the class alone, called as `m.contains(text)`: `E` is never named, and is `D`, so that the
provider's check can ask whether a class's own `contains` hides this one. It is `noexcept` where the class's `find`
is, as it is for `multi_searcher`, `fold_searcher` and `normalized_searcher`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text to search, UTF-8 |

## Return value

`true` when the pattern, or one of them, occurs in the text, `false` otherwise; `true` for an empty pattern.

## Complexity

As the class's `find` from the start: for a `multi_searcher` linear in the length of the text up to the first
occurrence; for a `fold_searcher` and a `normalized_searcher` linear in the length of the text for the mapping, and a
scan linear in the text and the pattern ([fold_searcher](../../fold_searcher/README.md) says how).

## Exceptions

What the class's `find` throws; none for the members of the library, whose `find` is `noexcept`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::multi_searcher banned{"spam", "scam"};
    println("{} {}", banned.contains("buy spam"), banned.contains("hello"));
}
```

Output:

```text
true false
```

Without regard to the way a name was written:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::normalized_searcher name("Zoë");
    for (string file : {"Zoë.txt", "zoe.txt", "Zoë (1).txt"}) {
        print("{} ", name.contains(file));
    }
    println();
}
```

Output:

```text
true false true 
```

## See also

- [multi_searcher::find](../../multi_searcher/find.md), [fold_searcher::find](../../fold_searcher/find.md): where
  it occurs
- [sgcl::txt::mixin::matcher\<D\>](README.md)
