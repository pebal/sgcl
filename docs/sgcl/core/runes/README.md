[sgcl](../../README.md) › [core](../README.md)

# sgcl::runes

```cpp
#include <sgcl/core/slice.h>   // or <sgcl/core.h>

namespace sgcl {
    class runes {
    public:
        using families = sgcl::families<family::bidirectional<value_type>>;
    };
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::runes` is the code points of a UTF-8 text, decoded as they are walked: what `runes()` of a
[string](../string/README.md) or of a text [slice](../slice/README.md) returns, and what Go's `for i, r := range s` walks. It is a
bidirectional range of `char32_t` over a slice of the text, which holds the text's object for as long as the range lives, so
`for (char32_t c : string("żółw").runes())` walks a temporary string safely. Nothing is stored: each code point is
decoded when the walk reaches it, and an invalid byte is one code point, `utf8::replacement`.

The [iterator](../runes-iterator/README.md) knows the byte position of its code point and the bytes it takes, for the code that
goes back to the bytes. The range is a range of the library — it declares
[family::bidirectional](../family/bidirectional.md)`<char32_t>` (and so `enumerable<char32_t>`) and derives
[mixin::container_ops](../mixin/container_ops/README.md)`<runes, char32_t>`: `contains`, `count_of`, `exists`,
`for_each`, `last_index_of` from the back and the other questions are asked of the code points, and a function
over the code points of any text takes `const req::declares<family::bidirectional<char32_t>> auto&` and is given
`s.runes()`. `begin<char32_t>()` of a string or a text slice is this range's iterator
([string::begin](../string/begin.md), [slice::begin](../slice/begin.md)): a string itself walks its characters
and declares no family of code points.

## Rules

- The text is read as it is when the walk reaches it: a range over a string reads an immutable text; a range over a
  slice of a buffer reads what the buffer holds at that moment, as the slice does.
- An iterator refers to the text, not to the range: it is valid while the text's object lives, which the range and
  every slice of the text keep.

## Member types

| Type | Definition |
|---|---|
| `value_type` | `char32_t` |
| `size_type` | `size_t` |
| [iterator](../runes-iterator/README.md) | a bidirectional iterator whose `*` is a code point, `char32_t`, with its byte position and its width |
| `const_iterator` | `iterator` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](runes.md) | constructs the range over a text |
| `(destructor)` | drops the slice of the text |

#### Iterators

| Function | Description |
|---|---|
| [begin](begin.md) | an iterator to the first code point |
| [end](end.md) | the iterator past the last code point |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the text has no bytes |
| [count](count.md) | the number of code points, walked |

#### Observers

| Function | Description |
|---|---|
| [text](text.md) | the slice of the text the range walks |

#### From mixin::container_ops

The questions asked of the code points, carried by every range of the library
([mixin::container_ops](../mixin/container_ops/README.md)).

| Function | Description |
|---|---|
| [contains](../mixin/container_ops/contains.md) | checks whether the text has a code point |
| [index_of](../mixin/container_ops/index_of.md) | the position, in code points, of the first one equal to a value |
| [last_index_of](../mixin/container_ops/last_index_of.md) | the position, in code points, of the last one equal to a value, walked from the back |
| [find_index](../mixin/container_ops/find_index.md) | the position, in code points, of the first one the predicate accepts |
| [find_if](../mixin/container_ops/find_if.md) | the first code point the predicate accepts, in an `optional`: the iterator gives values, not elements |
| [exists](../mixin/container_ops/exists.md) | checks whether the predicate accepts some code point |
| [all](../mixin/container_ops/all.md) | checks whether the predicate accepts every code point |
| [count_of](../mixin/container_ops/count_of.md) | the number of code points the predicate accepts |
| [min](../mixin/container_ops/min.md), [max](../mixin/container_ops/max.md) | the smallest, the largest code point |
| [for_each](../mixin/container_ops/for_each.md) | calls a function with every code point |
| [is_sorted](../mixin/container_ops/is_sorted.md), [binary_search](../mixin/container_ops/binary_search.md), [sorted_index_of](../mixin/container_ops/sorted_index_of.md), [lower_bound](../mixin/container_ops/lower_bound.md), [upper_bound](../mixin/container_ops/upper_bound.md) | the questions of a sorted range, asked of the code points in the order of the text |

## Complexity

A step of the iterator decodes one code point, forwards or backwards: constant. `count`, and every question
of [mixin::container_ops](../mixin/container_ops/README.md), walks the text: linear in its bytes; `last_index_of` from the back,
stopping at the first hit.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// The code points of any text, from the back: a function over the family
char32_t last_rune(const req::declares<family::bidirectional<char32_t>> auto& r) {
    auto it = r.end();
    return *--it;
}

int main() {
    string s = "Żółw 😀";
    for (auto it = s.runes().begin(); it != s.runes().end(); ++it) {
        print("{}:{:x}{}", it.pos(), uint32_t(*it), it.pos() + it.width() < s.size() ? " " : "\n");
    }

    runes letters = s.runes();
    println("{} code points in {} bytes", letters.count(), s.size());
    println("{} upper, emoji {}", letters.count_of(unicode::is_upper),
            letters.exists([](char32_t c) { return c >= 0x1F600; }));
    println("{:x} {}", uint32_t(last_rune(s.runes())), letters.last_index_of(U'ó'));
}
```

Output:

```text
0:17b 2:f3 4:142 6:77 7:20 8:1f600
6 code points in 12 bytes
1 upper, emoji true
1f600 1
```

## See also

- [utf8](../utf8/README.md): the decoding a step does
- [unicode](../unicode/README.md): the questions asked of a code point
- [string](../string/README.md), [slice](../slice/README.md), [mixin::text](../mixin/text/README.md): `runes()`, `rune_count()` and `decode(pos)`
  of a text
