[sgcl](../../README.md) › [concurrent](../README.md) › [map](README.md)

# sgcl::concurrent::map\<Key, T, Hash, KeyEqual\>::begin, cbegin

```cpp
iterator begin() noexcept;                 // (1)
const_iterator begin() const noexcept;     // (2)
const_iterator cbegin() const noexcept;    // (3)
```

Returns an iterator to the first element of the list: a walk from the start the map keeps before its first element
([How it works](README.md#how-it-works)) over the dummies of the buckets and the erased nodes to the first element
that is there. The elements come in the order of the list, the bit reversal of their hashes, which depends on the
keys alone, not on the order of the insertions. An empty map gives [end()](end.md).

## Parameters

None.

## Return value

An iterator to the first element, or `end()` when the walk found none.

## Complexity

The cost of [empty](empty.md): the dummies and the erased nodes between the start and the first element, constant
amortized over the erasures while nothing is inserted before the start, and after keys inserted before the first
element and erased again, linear in the dummies between the lowest bucket inserted into since the last call and the
first element, at most the buckets in use, which fall as the elements go; the first call after a chain of erasures
also takes out, once, the dead dummies the chain left there. A full iteration is linear in the elements, the buckets in
use and the dead dummies not yet taken out, which its steps take out (none when the array doubled after `begin`: the
array the iterator holds was replaced), and
`while (!m.empty()) m.erase(m.begin())` linear in the elements.

## Exceptions

None.

## Notes

Lock-free. It writes nothing to the map but the one word of the start, when it moves it, the links of the dead
dummies it passes, which it takes out, and, once after the array doubled or the start bucket's dummy was taken out,
the start bucket's slot, as [empty](empty.md) does. The iterator holds its node by a `tracked_ptr`, and the bucket
array the call read: it is valid whatever the other threads do, and an increment walks the list from its node as
`begin` walks it from the start, taking out the dead dummies it passes. Iteration is weakly consistent: a pass skips the elements erased before it reaches them and may or may not
see the ones inserted meanwhile; `begin` finds every element whose insertion returned before the call and that no
thread erases while it runs, as [empty](empty.md) does.

Through an `iterator` the value of an element can be changed in place; the map does not synchronize that write
with the readers of the element ([Rules](README.md#rules)).

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::map<int, int> squares;
    for (int i : range(1, 9)) {
        squares.try_emplace(i, i * i);
    }

    vector<int> keys;
    int sum = 0;
    for (auto it = squares.cbegin(); it != squares.cend(); ++it) {
        keys.push_back(it->first);
        sum += it->second;
    }
    println("{} {}", keys, sum);
}
```

Sample output:

```text
[8, 4, 2, 6, 1, 5, 3, 7] 204
```

## See also

- [end, cend](end.md): the iterator past the last element
- [find](find.md): an iterator to the element under a key
- [sgcl::concurrent::map\<Key, T, Hash, KeyEqual\>](README.md)
