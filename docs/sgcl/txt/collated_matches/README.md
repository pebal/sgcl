[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::collated_matches

```cpp
#include <sgcl/txt/collate.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class collated_matches
    : public sgcl::mixin::container_ops<collated_matches, string_slice> {
    public:
        using families = sgcl::families<family::occurrences>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::collated_matches` is every occurrence of a pattern in a text counting as equal what a
[collator](../collator/README.md) counts as equal, the text weighed a single time for all of them: the counterpart, for a
search by collation, of [fold_matches](../fold_matches/README.md). It is a range of the library
([mixin::container_ops](../../core/mixin/container_ops/README.md)), like [words](../words/README.md) and [graphemes](../graphemes/README.md):
constructed from the text and the pattern, deciding as it walks.

The element is a [slice](../../core/slice/README.md) of the original text, the bytes the match covers — which need not be as
many as the pattern has, a pattern of `resume` matching eight of them in `résumé` — and the
[iterator](../collated_matches-iterator/README.md) answers [pos](../collated_matches-iterator/pos.md) and
[size](../collated_matches-iterator/size.md) where the position rather than the bytes is wanted. The occurrences do
not overlap: the next is looked for past the end of the last. The rules of a match are those of
[collator::find](../collator/find.md).

## Rules

- The weighed text is too large to copy into every iterator, so the range holds it with the pattern in one tracked
  object, and the iterator points at that. A loop over a temporary is safe, and so is an iterator that outlives the
  range it came from.
- The text is held as it was given, a slice with the object its bytes lie in, never a copy of a piece: a string is held
  whole, a piece of one as that piece of that string, so the elements are slices of the caller's object, and that
  object lives as long as the range or an element does. A literal, a pointer or a `std::string` is held as the string
  made of it at the call.
- A pattern weighed by another collator than the range's is weighed again once, where the range is built, rather
  than at every step of the walk.
- An empty pattern matches nowhere: a range of every position is not what anyone asking this question wants, and it
  would not end.
- Nothing in a range changes after it is built: it may be walked by any number of threads at once.
- A copy shares the walk's state. A range moved from is the empty one, as one made with nothing; assigned to, it
  is the new one.

## Member types

| Type | Definition |
|---|---|
| `searcher_type` | [collated_searcher](../collated_searcher/README.md) |
| `value_type` | `string_slice` |
| `size_type` | `size_t` |
| [iterator](../collated_matches-iterator/README.md) | a forward iterator whose `*` is the slice of a match, with its byte position and size |
| `const_iterator` | `iterator` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](collated_matches.md) | weighs the text and the pattern |
| `(destructor)` | drops the reference to the weighed text |

#### Iterators

| Function | Description |
|---|---|
| [begin](begin.md) | an iterator to the first occurrence |
| [end](end.md) | the iterator past the last occurrence |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether there is no occurrence |
| [count](count.md) | the number of occurrences, walked |

#### Observers

| Function | Description |
|---|---|
| [text](text.md) | the text the range walks |
| [pattern](pattern.md) | the pattern, weighed |

#### From mixin::container_ops

The questions asked of the matches, carried by every range of the library
([mixin::container_ops](../../core/mixin/container_ops/README.md)).

| Function | Description |
|---|---|
| [contains](../../core/mixin/container_ops/contains.md) | checks whether a match is equal to a text, byte for byte |
| [index_of](../../core/mixin/container_ops/index_of.md) | the position, in matches, of the first one equal to a text |
| [find_index](../../core/mixin/container_ops/find_index.md) | the position, in matches, of the first one the predicate accepts |
| [exists](../../core/mixin/container_ops/exists.md) | checks whether the predicate accepts some match |
| [all](../../core/mixin/container_ops/all.md) | checks whether the predicate accepts every match |
| [count_of](../../core/mixin/container_ops/count_of.md) | the number of matches the predicate accepts |
| [for_each](../../core/mixin/container_ops/for_each.md) | calls a function with every match |

## Complexity

Building weighs the text, linear in its length. A whole walk is one scan of the weighed elements, linear in the text and
the pattern: a pattern of up to eight elements is walked at each place, a longer one found by the failure function of
Knuth, Morris and Pratt over the elements, which reads each place once. It is one pass, where a loop over
[collator::find](../collator/find.md) weighs the text again for every occurrence and is quadratic
([Benchmarks: collation](../benchmarks.md#collation)).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::collator search{{.strength = txt::strength::primary}};
    string text = "Résumé, resume, RESUME and re-sume";
    for (auto m : txt::collated_matches(search, text, "resume")) {  // slices of the text
        print("[{}]", m);
    }
    println();
    txt::collated_text weighed{search, text};  // or keep the text
    auto pattern = weighed.searcher("resume");  // and the pattern
    println("{}", weighed.count(pattern));
}
```

Output:

```text
[Résumé][resume][RESUME]
3
```

## See also

- [collated_searcher](../collated_searcher/README.md): the pattern weighed once
- [collated_text](../collated_text/README.md): a text weighed once and asked many questions
- [fold_matches, normalized_matches](../fold_matches/README.md): every occurrence without regard to case or spelling
- [family::occurrences](../family/occurrences.md): the family it declares
