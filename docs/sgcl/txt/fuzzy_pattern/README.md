[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::fuzzy_pattern

```cpp
#include <sgcl/txt/fuzzy.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class fuzzy_pattern;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::fuzzy_pattern` is a pattern matched the way a command palette and a picker of files match one (fzf, VS
Code's quick open): its characters in the text in order, not necessarily together, and of the ways they can be
placed the one a person means. [score](score.md) says how well a text matches, [match](match.md) also where — the
byte of each character of the pattern, for highlighting — and [rank](rank.md) orders candidates, the best first.
Go's and Python's standard libraries have nothing of the kind.

The best placement is found exactly, by an alignment of the pattern against the text in the manner of Smith and
Waterman: every matched character is worth `16`; a character at the start of the text `10` more, at the start of a
word (after a space, `/`, `_`, `-`, `.` and the like) `9`, a capital after a small letter or a digit after a letter
`7`, the first character of the pattern its place twice; a character right after the one before it `5` more; and a
gap between two matched characters costs `3` for its first skipped character and `1` for each one more, while what
comes before the first and after the last costs nothing. So `fb` finds `foo_bar` at its two word starts, `gN` the
`N` of `getName`, and a long path is worth no less for its length alone.

## Rules

- A handle of one word, shared by copying ([operator==](operator_cmp.md) says whether two are one); a moved-from
  pattern is the same pattern, a move of the word being a copy. Nothing about it changes once it is made, and any
  number of threads ask one at once. Its characters, folded as the options say, are managed memory, so a pattern let
  go of is counted by the collector's trigger.
- A `fuzzy_pattern` takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<txt::fuzzy_pattern>` and `atomic_ref<txt::fuzzy_pattern>`, compared by identity.
- **The empty handle.** A default-constructed fuzzy_pattern holds none (`!p`): `operator bool` and `==` work on it,
  and every other operation throws `std::logic_error` ("sgcl::txt::fuzzy_pattern: an operation on an empty handle
  (default-constructed)") at the call. A fuzzy_pattern is given to it by an assignment. It is not the empty pattern,
  `fuzzy_pattern("")`, which scores 0 in any text.
- Characters are compared as [fuzzy_options](../fuzzy_options.md) says: without case unless the pattern has a capital
  (smart case), and with the accents of a letter dropped, so `lodz` finds `Łódź`.
- The work is the pattern's length times the text's; the positions are those of the best placement while that
  product is under 2^20, and of the leftmost placement past it (the score is still the best one's).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](fuzzy_pattern.md) | a pattern handle that holds none, or prepares the pattern |
| `(destructor)` | drops the reference to the prepared pattern |

#### Matching

| Function | Description |
|---|---|
| [score](score.md) | how well a text matches, or nothing |
| [match](match.md) | the score and where each character matched |
| [rank](rank.md) | the candidates that match, the best first |

#### Observers

| Function | Description |
|---|---|
| [pattern](pattern.md) | the pattern's text |
| [operator bool](operator_bool.md) | whether the handle holds a pattern |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles share one prepared pattern |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    vector<string> files = {"src/main.cpp", "docs/manual.md", "sgcl/txt/fuzzy.h", "tests/txt/fuzzy.cpp"};
    txt::fuzzy_pattern p("fuzh");
    for (size_t i : p.rank(files)) {
        println(files[i]);
    }
    txt::fuzzy_match m = *p.match("sgcl/txt/fuzzy.h");
    println("{} {}", m.score, m.positions);
}
```

Output:

```text
sgcl/txt/fuzzy.h
96 [9, 10, 11, 15]
```

## See also

- [fuzzy_score](../fuzzy_score.md), [fuzzy_find](../fuzzy_find.md): one pattern asked of one text
- [multi_searcher](../multi_searcher/README.md): literal texts
- [sgcl::txt](../README.md)
