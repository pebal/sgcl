[sgcl](../../README.md) › [core](../README.md) › [slice](README.md)

# sgcl::slice\<T\>::end, cend

```cpp
iterator end() const noexcept;             // (1) T not a byte of text
template<class K = value_type>
basic_iterator<K> end() const noexcept;    // (2) a slice of bytes of text
const_iterator cend() const noexcept;      // (3)
```

An iterator past the last element, of the kind `K` names ([begin](begin.md)).

1. A plain pointer, `T*`, on a slice of elements that are not bytes of text: one kind, `end()` takes no argument.
2. On a slice of bytes of text (`string_slice`, `slice<char>`, the `char8_t` forms) the iterator of the kind `K`
   names, `basic_iterator<K>` ([member types](README.md#member-types)); `K` is `value_type` or `char32_t`:
   - `K` = `value_type`, the default: the same pointer, `T*` (`iterator`);
   - `K` = `char32_t`: the iterator of the code points at the end of the text, a
     [runes::iterator](../runes-iterator/README.md); `s.end<char32_t>() == s.runes().end()`, and `--` from it is
     the last code point.
3. (1), or (2) of the default kind, as a `const T*`.

## Parameters

None.

## Return value

An iterator to the end: the pointer past the last element, or the code point iterator at byte `size()`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string text = "a,b";
    string_slice s = text;
    println("{} {}", s.end() - s.begin(), *(s.cend() - 1));

    // the last code point, one step back from the end of the code points
    string word = "żółw";
    string_slice letters = word;
    auto last = letters.end<char32_t>();
    --last;
    println("{} at {}", char(*last), last.pos());
}
```

Output:

```text
3 b
w at 6
```

## See also

- [begin, cbegin](begin.md): an iterator to the beginning, of either kind
- [sgcl::slice\<T\>](README.md)
