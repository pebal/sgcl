[sgcl](../../README.md) › [core](../README.md) › [string](README.md)

# sgcl::string::begin, cbegin

```cpp
template<class K = char>
basic_iterator<K> begin() const noexcept;    // (1)
const_iterator cbegin() const noexcept;      // (2)
```

Returns an iterator to the first character, of the kind `K` names: one template, whose iterator type,
`basic_iterator<K>` ([member types](README.md#member-types)), depends on `K`.

1. The iterator of the kind `K`:
   - `K` = `char`, the default: `const char*` (`iterator`), a pointer into the string's object — a contiguous,
     read-only iterator, since a string is never modified; what `for (char c : s)` and the algorithms of
     `std::ranges` walk. For the empty string it points at a terminator of its own and equals [end()](end.md).
   - `K` = `char32_t`: the code points of the UTF-8 text, decoded as they are walked — a
     [runes::iterator](../runes-iterator/README.md), bidirectional, the same iterator
     [runes()](../mixin/text/runes.md) hands out, so `s.begin<char32_t>() == s.runes().begin()`; `--` steps back
     one code point, and an invalid byte is one code point, `utf8::replacement`. The kind exists on a string of
     bytes, `string` and `u8string`, and not on `u16string`, `u32string` or `wstring`, whose unit is a character
     already (`u32string`'s `begin<char32_t>()` is its default kind). It takes part only there.
2. (1) of the default kind under the name of `std`.

## How it works

(1) of `char32_t` decodes the first code point when the iterator is made (one `utf8::decode`, 1–4 bytes read), each
`++` the next, each `--` the one before (up to four bytes read back for the start of the sequence, then one forward
decode). Nothing is stored and nothing is allocated: the iterator holds the view of the text and its byte
position.

## Parameters

None.

## Return value

An iterator to the first character: `data()`, or for `char32_t` the code point at byte 0.

## Complexity

Constant.

## Exceptions

None.

## Notes

The iterator is valid while some string holds the object, as the pointer of [data](data.md) is; the iterator of the
code points holds no reference to the string object itself, only to its characters. A string declares
`family::contiguous<char>` and walks its characters by default: a function over the code points of any text
takes `const req::declares<family::bidirectional<char32_t>> auto&` and is given `s.runes()`
([runes](../runes/README.md)).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <algorithm>
#include <iterator>

using namespace sgcl;

int main() {
    string text = "hello, world";
    println("{} {}", *text.begin(), std::count(text.begin(), text.end(), 'o'));

    // the code points: 7 bytes, 4 of them
    string word = "żółw";
    println("{} {}", word.size(), std::distance(word.begin<char32_t>(), word.end<char32_t>()));
    auto it = word.begin<char32_t>();
    ++it;
    println("{:x} at {}", uint32_t(*it), it.pos());
    println("{}", word.begin<char32_t>() == word.runes().begin());

    string empty;
    println("{}", empty.cbegin() == empty.cend());
}
```

Output:

```text
h 2
7 4
f3 at 2
true
true
```

## See also

- [end, cend](end.md): an iterator past the last character, of either kind
- [rbegin, crbegin](rbegin.md): a reverse iterator to the last character
- [runes](../runes/README.md), [runes::iterator](../runes-iterator/README.md): the range of the code points and its
  iterator
- [sgcl::string](README.md)
