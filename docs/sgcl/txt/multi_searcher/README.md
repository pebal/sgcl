[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::multi_searcher

```cpp
#include <sgcl/txt/multi_search.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class multi_searcher
    : public mixin::matcher<multi_searcher> {
    public:
        using families = sgcl::families<family::matcher>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::multi_searcher` is many literal texts looked for at once: Aho and Corasick's automaton, built once from the
patterns, finds the leftmost occurrence of any of them in one pass over the text, however many patterns there are.
Of the occurrences that start at one place the first listed wins — what a [regex](../regex/README.md)'s alternation of
them would give, and Go's `strings.Replacer` — or, built with `longest`, the longest. It is for escaping, the words of
a filter, the variables of a template, the keywords of a lexer; a single pattern is a [searcher](../searcher/README.md)'s,
and patterns that are not literal a [regex_set](../regex_set/README.md)'s. Go's standard library has no such search.

The patterns are bytes: UTF-8 found in UTF-8 always starts on a character. [replacer](../replacer/README.md) is the
replacement of pairs built on it.

## Rules

- A handle of one word to the automaton, shared by copying ([operator==](operator_cmp.md) says whether two are one);
  a moved-from searcher is the same searcher, a move of the word being a copy. Nothing about it changes once it is
  built, and any number of threads search with one at once.
- A default-constructed `multi_searcher` is the set of no patterns: [size](size.md) is 0 and it finds nothing;
  `multi_searcher{}` is the same. It is a searcher like any other, with no empty handle to test for.
- The patterns are copied into the searcher (a string a word, no character copied), from whichever form they come
  in, so the container they came from may change afterwards.
- A `multi_searcher` takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<txt::multi_searcher>` and `atomic_ref<txt::multi_searcher>`, compared by identity.
- An occurrence is a [literal_match](../literal_match.md): the index of its pattern and where it is in the text.
- The occurrences of [all](all.md) and [count](count.md) never overlap: each search starts where the occurrence before
  it ends. An empty pattern matches at every place; after it, a longer pattern may still start at the same place, and
  the empty one is next counted a code point on.
- Every member that takes a text only reads it, and takes it in one form, a [string_view](../../core/aliases.md),
  the standard's view, and reads it where it lies, a string or a slice at no barrier: a string or a piece of one, a
  `std::string`, a literal, a `const char*` or `char*`, each up to its NUL; a null pointer or an array without a NUL
  is no text there, as for `std::string_view`.

## How it works

The automaton's states are the prefixes of the patterns, a state each pattern byte at the most, numbered from the
shortest. A byte is one of the classes of the bytes the patterns use (a class for each distinct byte, one for every
other byte). The states nearest the start keep a row of the next state for every class, so that a step from them is
one load: as many states as 128 KiB of rows and 8 bytes a pattern byte hold, which is every state for patterns of
practice (a few hundred words). Past them a state keeps its edges sparse, about 20 bytes a state, and a step from it
follows the failures down to a state that has the edge or a row; over a text the failures followed are no more than
the bytes read, so a search stays linear. Where fewer than four bytes start a pattern, the walk jumps with `memchr` to
the next of them.

[all](all.md), [count](count.md) and [replace](replace.md) walk the text once, however the occurrences overlap: an
occurrence is known where it ends, and is handed on once no occurrence still being read can begin at or before it;
until then it waits, and so do the ones found after it, each the search from the end of the one before. No byte is
read twice, beside an empty pattern or a long one too. The automaton is built once (it allocates its tables then);
a search allocates nothing but what [all](all.md) and [replace](replace.md) return and, when more than eight
occurrences wait at once (they are found inside a longer one still being read), a list of them: at most twice the
longest pattern's length, 24 bytes each.

The automaton's tables are managed memory, so a searcher let go of is counted by the collector's trigger: 1000
searchers of 500 words each, let go of one after another, peak at 11.8 to 12.8 MB, where they peaked at 17 MB while
the tables were plain memory.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](multi_searcher.md) | the searcher of no patterns, or builds the automaton of the patterns |

#### Search

| Function | Description |
|---|---|
| [find](find.md) | the leftmost occurrence at or after a position |
| [all](all.md) | every occurrence, left to right, not overlapping |
| [count](count.md) | the number of those occurrences |
| [replace](replace.md) | every occurrence replaced by the text of its pattern |

#### Observers

| Function | Description |
|---|---|
| [size](size.md) | the number of patterns |
| [pattern](pattern.md) | a pattern by its index |

#### From txt::mixin::matcher

The question whose answer is the same in the patterns whose `find` answers with an `optional`
([mixin::matcher](../mixin/matcher/README.md)), for [family::matcher](../family/matcher.md), which the class declares.

| Function | Description |
|---|---|
| [contains](../mixin/matcher/contains.md) | checks whether any pattern occurs |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two searchers share one automaton |

## Complexity

Building is linear in the length of the patterns times the number of their distinct bytes, and so is the memory
the automaton holds: a table of the next state for every state and every distinct byte, 4 bytes an entry, the states
about as many as the bytes of the patterns. A megabyte of patterns using every byte value is a gigabyte of table;
a list of patterns from outside is worth a bound on its total length. A search is linear in the length of the text;
[all](all.md), [count](count.md) and [replace](replace.md) read it once for all the occurrences.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::multi_searcher words{"he", "she", "his", "hers"};
    for (auto m : words.all("ushers and his")) {
        println("{} at {}..{}", words.pattern(m.pattern), m.begin, m.end);
    }
    txt::multi_searcher longest({"he", "hers"}, true);
    println("{}", longest.find("ushers")->end);
}
```

Output:

```text
she at 1..4
his at 11..14
6
```

## See also

- [replacer](../replacer/README.md): pairs replaced in one pass
- [searcher](../searcher/README.md): one pattern
- [regex_set](../regex_set/README.md): many patterns that are not literal
- [sgcl::txt](../README.md)
- [family::matcher](../family/matcher.md),
  [mixin::matcher](../mixin/matcher/README.md): the family it declares and its provider
