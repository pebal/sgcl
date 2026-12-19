[sgcl](../../../README.md) › [txt](../../README.md) › [mixin](../README.md) › [prepared_text](README.md)

# sgcl::txt::mixin::prepared_text\<D\>::contains

```cpp
template<class E = D>
    requires std::same_as<E, D>
bool contains(const typename E::searcher_type& pattern) const noexcept;    // (1)
bool contains(string_view pattern) const noexcept;                         // (2)
```

Checks whether a pattern occurs in the prepared text: the class's `find(pattern)` from the start has a value —
[folded_text::find](../../folded_text/find.md), [collated_text::find](../../collated_text/find.md).

1. A pattern prepared once, the class's `searcher_type`: a [fold_searcher](../../fold_searcher/README.md) for a
   `folded_text`, a [normalized_searcher](../../fold_searcher/README.md) for a `normalized_text`, a
   [collated_searcher](../../collated_searcher/README.md) for a `collated_text`. A pattern of another kind does not
   compile. One weighed by another collator than the text's is weighed again here, with the text's own, and the
   answer is the one (2) gives. A template over the class alone, `E` being `D`, so that the parameter names `D`'s
   `searcher_type` only at a call, where `D` is complete: it is called as a plain function, `t.contains(p)`.
2. A pattern as text, folded, decomposed or weighed on the call.

- (1–2) A match takes whole characters and whole combining sequences, as [find_fold](../../find_fold.md) says, and
  counts as equal what the class counts as equal: case for a `folded_text`, the way a character was written for a
  `normalized_text`, whatever the collator ignores for a `collated_text`.

## Parameters

| Parameter | Description |
|---|---|
| `pattern` | the pattern to look for |

## Return value

`true` when the pattern occurs in the text, `false` otherwise; `true` for an empty pattern, `false` for one that is
not empty but of which a collator looks at nothing.

## Complexity

A scan linear in the text and the pattern, as the class's `find` says; (2), and (1) of another
collator, prepare the pattern first, linear in its length.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::normalized_text names(string("Zoe\u0308, Chloé, Noël"));
    for (string who : {"Zoë", "Chloe\u0301", "Noel"}) {
        print("{} ", names.contains(who));
    }
    println();

    txt::folded_text title(string("STRASSE 5"));
    txt::fold_searcher street("straße");  // prepared once
    println("{} {}", title.contains(street), title.contains(""));
}
```

Output:

```text
true true false 
true true
```

By a collator, the text weighed once and asked as often as you like:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::collated_text menu(txt::collator(txt::strength::primary), "Crème brûlée, café, thé");
    for (const char* dish : {"creme brulee", "CAFE", "the", "tea"}) {
        print("{} ", menu.contains(dish));
    }
    println();
}
```

Output:

```text
true true true false 
```

## See also

- [folded_text::find](../../folded_text/find.md), [collated_text::find](../../collated_text/find.md): where it occurs
- [count](../../folded_text/count.md): how many times
- [sgcl::txt::mixin::prepared_text\<D\>](README.md)
