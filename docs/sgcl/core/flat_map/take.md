[sgcl](../../README.md) › [core](../README.md) › [flat_map](README.md)

# sgcl::flat_map\<Key, T, Compare\>::take

```cpp
optional<mapped_type> take(const key_type& key) noexcept(/* see below */);               // (1)
template<class K> optional<mapped_type> take(const K& key) noexcept(/* see below */);    // (2)
```

Moves the value under `key` out of the map and erases the element; returns `nullopt` when the map does not hold
the key.

- (2) Takes part only when `Compare` declares `is_transparent`.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key of the element |

## Return value

The value that was under `key`, or `nullopt`.

## Complexity

Logarithmic in the size of the map, plus linear in the number of elements after it, which move down.

## Exceptions

- What the move constructor of `T` throws, and the move assignments of `Key` and `T`; none when they are
  noexcept.
- (2) What the calls of `Compare` with a `K` throw.

If the move of the value throws, the element stays in the map.

## Notes

`take` is what [sorted_map](../sorted_map/take.md) has: the value handed back where [erase](erase.md) gives a count.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_map<string, int> m = {{"a", 1}, {"b", 2}};
    optional<int> taken = m.take("a");
    println("{} {} {}", taken, m, m.take("a"));
}
```

Output:

```text
1 {"b": 2} nullopt
```

## See also

- [erase](erase.md): erases elements
- [sgcl::flat_map\<Key, T, Compare\>](README.md)
