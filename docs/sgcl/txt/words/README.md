[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::words

```cpp
#include <sgcl/txt/segment.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    using words = /* unspecified */;
    // a class: public sgcl::mixin::container_ops<…, string_slice>, with
    // using families = sgcl::families<family::segments>;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`txt::words` is the words of a text, by [UAX #29](https://www.unicode.org/reports/tr29/): the segments of
[word_breaks](../word_breaks/README.md) with a letter or a digit in them, the runs of spaces and the punctuation between them
left out. `"can't stop, won't stop"` is four words.

The range is constructed from the text, `txt::words(s)`, which looks like a call and is a construction, as
[runes](../../core/runes/README.md) is. Its element is a word, a [slice](../../core/slice/README.md) of the text, and its
[iterator](../words-iterator/README.md) knows the byte position of the element and its size, for the code that goes back to the
bytes. It is a range of the library ([mixin::container_ops](../../core/mixin/container_ops/README.md)): `count_of`, `exists`,
`find_if` and `for_each` are asked of the words.

## Rules

- A `words` holds a slice of the text, of a string or a piece of one, and with it the string's object, nothing
  copied: a string is taken whole as a slice of itself, and a range over a temporary text is safe. A literal or a
  `std::string` comes as a string made once at the construction, which the range holds, and a `std::string_view` as
  the copy the call spells, `txt::words(string(view))`; a text of [family::text](../../core/family/text.md) with an
  `as_slice()` of its own is written `txt::words(x.as_slice())`.
- Nothing is copied and nothing is allocated per element: an element is a [slice](../../core/slice/README.md) of the text, found
  as the walk reaches it. An invalid byte of UTF-8 is one code point, `U+FFFD`.
- An iterator refers to the text, not to the range: it is valid while the text's object lives.
- The rules keep an apostrophe and a decimal point inside a word (`don't`, `3.14`, `192.168.0.1`) and cut at a hyphen
  (`e-mail` is two words).
- Thai, Lao, Khmer, Burmese, Chinese and Japanese are cut into their words by a dictionary where one is in the
  program ([dictionaries](../dictionaries.md)), and by the rules alone where none is.
- The oracle and the table are those of [word_breaks](../word_breaks/README.md).
- `words` is an alias of a class template of the library that [graphemes](../graphemes/README.md),
  [word_breaks](../word_breaks/README.md), `words` and [sentences](../sentences/README.md) share, each its own type; the template is not
  part of the interface.
- A copy is the same range. A range moved from is the empty one, as one made with nothing; assigned to, it is the
  new one.

## Member types

| Type | Definition |
|---|---|
| `value_type` | `string_slice` |
| `size_type` | `size_t` |
| [iterator](../words-iterator/README.md) | a forward iterator whose `*` is a word, with its byte position and its size |
| `const_iterator` | `iterator` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](words.md) | constructs the range over a text |
| `(destructor)` | drops the slice of the text |

#### Iterators

| Function | Description |
|---|---|
| [begin](begin.md) | an iterator to the first word |
| [end](end.md) | the iterator past the last one |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether there is no word |
| [count](count.md) | the number of words, walked |

#### Observers

| Function | Description |
|---|---|
| [text](text.md) | the slice of the text the range walks |

#### From mixin::container_ops

The questions asked of the words, carried by every range of the library
([mixin::container_ops](../../core/mixin/container_ops/README.md)).

| Function | Description |
|---|---|
| [exists](../../core/mixin/container_ops/exists.md) | checks whether the predicate accepts some element |
| [all](../../core/mixin/container_ops/all.md) | checks whether the predicate accepts every element |
| [count_of](../../core/mixin/container_ops/count_of.md) | the number of elements the predicate accepts |
| [find_if](../../core/mixin/container_ops/find_if.md) | the first element the predicate accepts |
| [for_each](../../core/mixin/container_ops/for_each.md) | calls a function with every element |

## Complexity

A step of the iterator is linear in the bytes of the element it finds; `count` and every question of
[mixin::container_ops](../../core/mixin/container_ops/README.md) walk the text, linear in its bytes.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string s = "can't stop, won't stop: 3.14 e-mail";
    for (auto w : txt::words(s)) {
        print("[{}]", w);
    }
    println();
    println("{} words", txt::words(s).count());
}
```

Output:

```text
[can't][stop][won't][stop][3.14][e][mail]
7 words
```

## See also

- [graphemes](../graphemes/README.md), [word_breaks](../word_breaks/README.md), [sentences](../sentences/README.md), [line_breaks](../line_breaks/README.md):
  the other boundaries of a text
- [grapheme_count](../grapheme_count.md): the characters of a text counted
- [runes](../../core/runes/README.md): the code points of a text
- [family::segments](../family/segments.md): the family it declares
