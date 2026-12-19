[sgcl](../../README.md) › [txt](../README.md) › [regex_set](README.md)

# sgcl::txt::regex_set::regex_set

```cpp
regex_set() noexcept;                                                 // (1)
regex_set(std::initializer_list<regex_literal> patterns) noexcept;    // (2)
```

1. The set of no patterns: [size](size.md) is 0 and it matches nothing; `regex_set{}` is the same. It is a set like
   any other, not an empty handle.
2. A set of patterns the program writes as literals: `regex_set s{"^GET ", "error"}`. Each literal is read where the
   program is compiled, as a [regex](../regex/README.md)'s is — a `txt::regex_literal`, the type of a pattern
   written as a literal, which a program never names — and one that is not a pattern does not compile. Patterns
   that arrive while the program runs go through [compile](compile.md). Each is read again where the set is
   constructed, under the net of the stack the thread has left that [compile](../regex/compile.md#limits) describes;
   a literal nested deeper than that stack holds there has no error to give and ends the process with the reason
   (`sgcl::txt::regex: a literal pattern nested deeper than the thread's stack holds …`), where it ran off the end of
   the stack before.

A set is copied as a handle, by copying its word; a move is a copy of the word, so a set moved from is the same set.

## Parameters

| Parameter | Description |
|---|---|
| `patterns` | the patterns, string literals |

## Complexity

- (1) Constant.
- (2) Linear in the length of the patterns.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex_set words{"(?i)\\bkot\\b", "(?i)\\bpies\\b"};
    txt::regex_set copy = words;
    txt::regex_set none;
    println("{} {}", words.matches("Kot i pies"), copy.size());
    println("{} {}", none.size(), none.contains("kot"));
}
```

Output:

```text
[0, 1] 2
0 false
```

## See also

- [compile](compile.md): patterns from outside
- [sgcl::txt::regex_set](README.md)
