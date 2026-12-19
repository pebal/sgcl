[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::fold_searcher, normalized_searcher

```cpp
#include <sgcl/txt/search.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    using fold_searcher = /* a pattern folded once */;
    using normalized_searcher = /* a pattern decomposed once */;
    // each a class: public mixin::matcher<…>, with
    // using families = sgcl::families<family::matcher>;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::fold_searcher` is a pattern folded once ([fold_case](../fold_case.md)), for the loop that asks the same
question of many texts without regard to case; `sgcl::txt::normalized_searcher` is a pattern decomposed and put in
canonical order once, for the same loop without regard to the way a text was written. The two are one class over
two mappings, with one interface: what this page and the pages of the members say of one holds for the other, the
folding read as the decomposition. A searcher keeps the pattern as it was given, as [searcher](../searcher/README.md) does,
so that it can say what it looks for.

What a searcher saves is the pattern's mapping; its [find](find.md), [contains](../mixin/matcher/contains.md)
and [count](count.md) still map the text on every call. The other way round — one text asked many
questions — is a [folded_text](../folded_text/README.md) or a [normalized_text](../folded_text/README.md), which takes a searcher as its
pattern; every occurrence of one pattern in one text is [fold_matches](../fold_matches/README.md). A match takes whole
characters and whole combining sequences, as [find_fold](../find_fold.md) and [find_normalized](../find_normalized.md)
say: the one-shot functions, the prepared text, the prepared pattern and the ranges all answer the same.

## Rules

- Nothing in it changes after it is built: one searcher may be used by any number of threads at once.
- A copy is the same pattern. A searcher moved from is the searcher of the empty pattern, its `pattern()` empty
  too, and answers as one built from `""`; assigned to, it is the new one.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](fold_searcher.md) | maps the pattern |
| `(destructor)` | drops the pattern and its mapping |

#### Search

| Function | Description |
|---|---|
| [find](find.md) | the first occurrence in a text, at or after a position |
| [count](count.md) | the number of occurrences that do not overlap |

#### Observers

| Function | Description |
|---|---|
| [pattern](pattern.md) | the pattern as it was given |
| [size](size.md) | the number of code points the pattern mapped to |
| [empty](empty.md) | checks whether the pattern mapped to nothing |
| [points](points.md) | the code points the pattern mapped to |

#### From txt::mixin::matcher

The question whose answer is the same in the patterns whose `find` answers with an `optional`
([mixin::matcher](../mixin/matcher/README.md)), for [family::matcher](../family/matcher.md), which the class declares.

| Function | Description |
|---|---|
| [contains](../mixin/matcher/contains.md) | checks whether the pattern occurs in a text |

## Complexity

Building is linear in the length of the pattern. A search maps the text, linear in its length, and scans it, linear in
the text and the pattern: a pattern of up to eight code points is compared whole at each place its first code point
stands, at most eight comparisons a place; a longer one the same way while those comparisons stay within twice the
places passed and four times the pattern, and from there on by the failure function of Knuth, Morris and Pratt, which
reads each place once.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::fold_searcher street("straße");
    for (string t : {"STRASSE", "Strasse 5", "ulica"}) {
        print("{} ", street.contains(t));
    }
    println();

    txt::normalized_searcher cafe("cafe\u0301");
    println("{}", cafe.find("Le café du coin").has_value());
}
```

Output:

```text
true true false 
true
```

## See also

- [folded_text, normalized_text](../folded_text/README.md): a text mapped once
- [fold_matches, normalized_matches](../fold_matches/README.md): every occurrence, as a range
- [find_fold](../find_fold.md), [find_normalized](../find_normalized.md): the one-shot forms
- [searcher](../searcher/README.md): a pattern of bytes
- [family::matcher](../family/matcher.md),
  [mixin::matcher](../mixin/matcher/README.md): the family it declares and its provider
