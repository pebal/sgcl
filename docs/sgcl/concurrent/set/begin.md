[sgcl](../../README.md) › [concurrent](../README.md) › [set](README.md)

# sgcl::concurrent::set\<Key, Hash, KeyEqual\>::begin, cbegin

```cpp
iterator begin() noexcept;                 // (1)
const_iterator begin() const noexcept;     // (2)
const_iterator cbegin() const noexcept;    // (3)
```

Returns an iterator to the first element of the list: a walk from the start the set keeps before its first element
([How it works](README.md#how-it-works)) over the dummies of the buckets and the erased nodes to the first element
that is there. The keys come in the order of the list, the bit reversal of their hashes, which depends on the keys
alone, not on the order of the insertions. An empty set gives [end()](end.md). `iterator` and `const_iterator` are
one type: the keys are const.

## Parameters

None.

## Return value

An iterator to the first element, or `end()` when the walk found none.

## Complexity

The cost of [empty](empty.md): the dummies and the erased nodes between the start and the first element, constant
amortized over the erasures while nothing is inserted before the start, and after keys inserted before the first
element and erased again, linear in the dummies between the lowest bucket inserted into since the last call and the
first element, at most the buckets in use, which fall as the elements go; the first call after a chain of erasures
also takes out, once, the dead dummies the chain left there. A full iteration is linear in the keys, the buckets in
use and the dead dummies not yet taken out, which its steps take out (none when the array doubled after `begin`: the
array the iterator holds was replaced), and
`while (!s.empty()) s.erase(s.begin())` linear in the keys.

## Exceptions

None.

## Notes

Lock-free. It writes nothing to the set but the one word of the start, when it moves it, the links of the dead
dummies it passes, which it takes out, and, once after the array doubled or the start bucket's dummy was taken out,
the start bucket's slot, as [empty](empty.md) does. The iterator holds its node by a `tracked_ptr`, and the bucket
array the call read: it is valid whatever the other threads do, and an increment walks the list from its node as
`begin` walks it from the start, taking out the dead dummies it passes. Iteration is weakly consistent: a pass skips the elements erased before it reaches them and may or may not
see the ones inserted meanwhile; `begin` finds every element whose insertion returned before the call and that no
thread erases while it runs, as [empty](empty.md) does.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::set<int> numbers = {1, 2, 3, 4, 5, 6, 7, 8};

    vector<int> keys;
    for (auto it = numbers.cbegin(); it != numbers.cend(); ++it) {
        keys.push_back(*it);
    }
    println("{}", keys);
}
```

Sample output:

```text
[8, 4, 2, 6, 1, 5, 3, 7]
```

## See also

- [end, cend](end.md): the iterator past the last element
- [find](find.md): an iterator to the element equal to a key
- [sgcl::concurrent::set\<Key, Hash, KeyEqual\>](README.md)
