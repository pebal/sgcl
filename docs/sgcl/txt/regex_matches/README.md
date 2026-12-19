[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::regex_matches

```cpp
#include <sgcl/txt/regex.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class regex_matches {
    public:
        using families = sgcl::families<sgcl::family::enumerable<value_type>>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::regex_matches` is every match of a [regex](../regex/README.md) in a text, one after another and never
overlapping: what [regex::all](../regex/all.md) returns, Python's `re.finditer`. It is a range of the library
([mixin::container_ops](../../core/mixin/container_ops/README.md)), like [words](../words/README.md) and [graphemes](../graphemes/README.md): decided
as it is walked rather than gathered into a container first, so a walk that stops at the first match it wants
searches no further.

The next match is looked for from the end of the last. A match of no width — what `(?:)|x` or `\b` finds — moves
the search on by one code point, or the range would stand still.

## Rules

- A range holds the compiled pattern and a slice of the text, with the object the characters lie in, nothing copied.
  It needs neither the regex nor the string it came from to stay alive, and a loop over a temporary string is safe.
  A range is made of a regex that holds a pattern: one made of an empty regex (default-constructed) is refused at
  the construction with `std::invalid_argument`.
- The iterator carries the pattern and the text itself rather than a pointer back to the range: a copy of it
  outlives the range it came from. Each iterator has a machine of its own, the scratch of a search sized from the
  pattern: [begin](begin.md) makes one for the walk, about 40 ns and one allocation, and it serves every step after.
  A copy stands at the same match without one and makes its own at its first step, so copies walk on their own; a
  copy that is only read or compared allocates nothing. A move of an iterator is a copy: the iterator moved from
  stands where it stood and may still be stepped.
- Each walk searches again: [count](count.md) and [empty](empty.md) walk the text, and
  nothing is stored.
- A copy is the same range. A range moved from is the empty one, as one made with nothing; assigned to, it is the
  new one. The [regex](../regex/README.md) it came from is a handle, and a regex moved from is still the pattern.

## Member types

| Type | Definition |
|---|---|
| `value_type` | [match](../match/README.md) |
| `size_type` | `size_t` |
| `iterator` | a forward iterator whose `*` is a `const match&`; two iterators are equal at the same match, or both at the end |
| `const_iterator` | `iterator` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](regex_matches.md) | constructs the range over a text |
| `(destructor)` | drops the pattern and the slice of the text |

#### Iterators

| Function | Description |
|---|---|
| [begin](begin.md) | an iterator to the first match |
| [end](end.md) | the iterator past the last match |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether there is no match |
| [count](count.md) | the number of matches, walked |

#### Observers

| Function | Description |
|---|---|
| [text](text.md) | the slice of the text the range walks |

#### From mixin::container_ops

The questions asked of the matches, carried by every range of the library
([mixin::container_ops](../../core/mixin/container_ops/README.md)).

| Function | Description |
|---|---|
| [find_if](../../core/mixin/container_ops/find_if.md) | the first match the predicate accepts |
| [find_index](../../core/mixin/container_ops/find_index.md) | the position, in matches, of the first one the predicate accepts |
| [exists](../../core/mixin/container_ops/exists.md) | checks whether the predicate accepts some match |
| [all](../../core/mixin/container_ops/all.md) | checks whether the predicate accepts every match |
| [count_of](../../core/mixin/container_ops/count_of.md) | the number of matches the predicate accepts |
| [min](../../core/mixin/container_ops/min.md), [max](../../core/mixin/container_ops/max.md) | the first, the last match in the order of a comparison given |
| [for_each](../../core/mixin/container_ops/for_each.md) | calls a function with every match |

## Complexity

A step of the iterator is one search from where the last match ended, linear in the length of the rest of the text
times the length of the pattern: a whole walk is quadratic in the length of the text at worst, when a search goes on
past each match ([regex](../regex/README.md#complexity)).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex_matches words = txt::regex("\\w+").all("Zażółć gęślą jaźń");
    for (const auto& m : words) {
        print("{}@{} ", m.text(), m.begin_at());
    }
    println();
    println("{} words, a long one: {}", words.count(),
            words.exists([](const txt::match& m) { return m.text().size() > 10; }));
}
```

Output:

```text
Zażółć@0 gęślą@11 jaźń@20 
3 words, a long one: false
```

## See also

- [regex::all](../regex/all.md): what makes the range
- [match](../match/README.md): the element
- [mixin::container_ops](../../core/mixin/container_ops/README.md)
