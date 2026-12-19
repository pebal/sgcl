[sgcl](../../README.md) › [txt](../README.md) › [multi_searcher](README.md)

# sgcl::txt::multi_searcher::multi_searcher

```cpp
multi_searcher() noexcept;                                                                // (1)
explicit multi_searcher(const req::declares<family::elements<string>> auto& patterns,     // (2)
                        bool longest = false) noexcept;
template<class B, class E> requires req::declares<B, family::elements<string>>
explicit multi_searcher(const expected<B, E>& patterns, bool longest = false);            // (3)
explicit multi_searcher(span<const string> patterns, bool longest = false) noexcept;      // (4)
multi_searcher(std::initializer_list<string> patterns, bool longest = false) noexcept;    // (5)
```

Builds the automaton of the patterns, in their order of preference: of the occurrences that start at one place, the
one listed first wins, or with `longest` the longest (and of equal ones the first listed).

1. The searcher of no patterns: [size](size.md) is 0 and it finds nothing; `multi_searcher{}` is the same. It is a
   searcher like any other, not an empty handle.
2. The patterns of a container that keeps strings with their owner: a [vector](../../core/vector/README.md), a
   [dynamic_array](../../core/dynamic_array/README.md), a [slice](../../core/slice/README.md), or a class of the
   program's that declares [family::elements\<string\>](../../core/family/elements.md).
3. An [expected](../../core/expected/README.md) of such a container, passed whole (an `expected<vector<string>, E>`),
   taken as its value: copied as the container of (2) is, with no `*` at the call; without a value,
   `bad_expected_access<E>` with the error's message. Explicit, as (2) is.
4. Any other contiguous strings, an array on the stack.
5. The patterns as a list, `multi_searcher words{"he", "she"}`.

- (2–5) The patterns are copied into the searcher (a string a word, no character copied), so the container may change
  afterwards.

A list of none finds nothing; the same pattern twice is found under its first index. A searcher is copied as a
handle, by copying its word; a move is a copy of the word, so a searcher moved from is the same searcher.

## Parameters

| Parameter | Description |
|---|---|
| `patterns` | the patterns, bytes |
| `longest` | whether the longest of the occurrences at a place wins rather than the first listed |

## Complexity

Linear in the length of the patterns (and a sort of them), in time and in memory: about 24 bytes a state, the states
about as many as the bytes of the patterns, and the rows of the states nearest the start, 4 bytes a class each, within
max(128 KiB, 8 bytes a pattern byte); see [How it works](README.md#how-it-works).

## Exceptions

- (1–2), (4–5) None.
- (3) `bad_expected_access<E>` with the error's message when `patterns` holds no value.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::multi_searcher first{"a", "ab"};
    txt::multi_searcher longest({"a", "ab"}, true);
    println("{} {}", first.find("ab")->end, longest.find("ab")->end);

    vector<string> words = {"kot", "pies"};
    txt::multi_searcher pets(words);
    words.clear();
    println("{} {} {}", pets.count("kot i pies"), pets.pattern(1), txt::multi_searcher().size());
}
```

Output:

```text
1 2
2 pies 0
```

## See also

- [find](find.md)
- [sgcl::txt::multi_searcher](README.md)
