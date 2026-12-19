[sgcl](../../README.md) › [core](../README.md) › [string](README.md)

# sgcl::string::end, cend

```cpp
template<class K = char>
basic_iterator<K> end() const noexcept;    // (1)
const_iterator cend() const noexcept;      // (2)
```

Returns an iterator past the last character, of the kind `K` names ([begin](begin.md)): one template, whose
iterator type, `basic_iterator<K>` ([member types](README.md#member-types)), depends on `K`.

1. The iterator of the kind `K`:
   - `K` = `char`, the default: `data() + size()` (`iterator`), which points at the terminator. For the empty
     string it equals [begin()](begin.md).
   - `K` = `char32_t`: the iterator of the code points at the end of the text, a
     [runes::iterator](../runes-iterator/README.md); `s.end<char32_t>() == s.runes().end()`, and `--` from it is
     the last code point. The kind exists on a string of bytes, `string` and `u8string`, as for `begin`. It takes
     part only there.
2. (1) of the default kind under the name of `std`.

## Parameters

None.

## Return value

An iterator past the last character: `data() + size()`, or for `char32_t` the code point iterator at byte `size()`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <algorithm>

using namespace sgcl;

int main() {
    string entry = "name=alice";
    auto equals = std::find(entry.begin(), entry.end(), '=');
    if (equals != entry.end()) {
        string key(entry.begin(), equals);
        string value(equals + 1, entry.cend());
        println("{} {}", key, value);
    }
    println("{}", std::find(entry.begin(), entry.end(), '#') == entry.end());

    // the last code point, one step back from the end of the code points
    string word = "żółw";
    auto last = word.end<char32_t>();
    --last;
    println("{} at {}", char(*last), last.pos());
}
```

Output:

```text
name alice
true
w at 6
```

## See also

- [begin, cbegin](begin.md): an iterator to the first character, of either kind
- [rend, crend](rend.md): a reverse iterator before the first character
- [sgcl::string](README.md)
