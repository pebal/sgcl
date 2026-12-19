[sgcl](../../README.md) › [core](../README.md) › [slice](README.md)

# sgcl::slice\<T\>::begin, cbegin

```cpp
iterator begin() const noexcept;             // (1) T not a byte of text
template<class K = value_type>
basic_iterator<K> begin() const noexcept;    // (2) a slice of bytes of text
const_iterator cbegin() const noexcept;      // (3)
```

An iterator to the first element.

1. A plain pointer, `T*`, on a slice of elements that are not bytes of text (a `slice<int>`, a
   `slice<const byte>`, a `slice<const char16_t>`): one kind of iterator, `begin()` takes no argument.
2. On a slice of bytes of text — `string_slice`, `slice<char>` and the `char8_t` forms — the iterator of the kind
   `K` names, `basic_iterator<K>` ([member types](README.md#member-types)); `K` is `value_type` or `char32_t`:
   - `K` = `value_type`, the default: the same pointer, `T*` (`iterator`), what `for (char c : s)` and the
     algorithms of `std::ranges` walk;
   - `K` = `char32_t`: the code points of the UTF-8 text, decoded as they are walked — a
     [runes::iterator](../runes-iterator/README.md), bidirectional, the same iterator
     [runes()](../mixin/text/runes.md) hands out, so `s.begin<char32_t>() == s.runes().begin()`; `--` steps back
     one code point, and an invalid byte is one code point, `utf8::replacement`.
3. (1), or (2) of the default kind, as a `const T*`.

Equal to [end](end.md) for an empty slice.

## How it works

(2) of `char32_t` decodes the first code point when the iterator is made (one `utf8::decode`, 1–4 bytes read), each
`++` the next, each `--` the one before (up to four bytes read back for the start of the sequence, then one forward
decode); nothing is stored and nothing is allocated.

## Parameters

None.

## Return value

An iterator to the beginning: the pointer to the first element, or the code point iterator at byte 0.

## Complexity

Constant.

## Exceptions

None.

## Notes

The iterator is a raw pointer, or a view of the bytes and a position, and keeps nothing alive: it is valid while
the slice, or another holder of the owner, lives.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <iterator>
#include <numeric>

using namespace sgcl;

int main() {
    vector v = {1, 2, 3, 4};
    slice<const int> s = v.as_slice(1);
    println("{} {}", *s.begin(), std::accumulate(s.cbegin(), s.cend(), 0));

    // a text slice: the bytes by default, the code points by begin<char32_t>()
    string text = "zażółć";
    string_slice tail = text.as_slice(2);
    println("{} {}", tail.size(), std::distance(tail.begin<char32_t>(), tail.end<char32_t>()));
    println("{:x} {}", uint32_t(*tail.begin<char32_t>()), tail.begin<char32_t>() == tail.runes().begin());
}
```

Output:

```text
2 9
8 4
17c true
```

## See also

- [end, cend](end.md): an iterator to the end, of either kind
- [rbegin, crbegin](rbegin.md): a reverse iterator
- [runes](../runes/README.md), [runes::iterator](../runes-iterator/README.md): the range of the code points and its
  iterator
- [sgcl::slice\<T\>](README.md)
