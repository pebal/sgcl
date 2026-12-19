[sgcl](../../README.md) › [concurrent](../README.md) › [cache](README.md)

# sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>::capacity

```cpp
size_type capacity() const noexcept;
```

Returns the capacity in effect: the number of entries the cache keeps or, with a weight function, the most its
entries weigh together, as the constructor was given it, at most `INT64_MAX` (2^63 − 1). A larger one asked,
`SIZE_MAX` among them, is taken as `INT64_MAX`, never refused, and this is what returns it. An insertion that takes
the size, or the weight, past it evicts down to it.

## Parameters

None.

## Return value

The capacity in effect, at most `INT64_MAX`.

## Complexity

Constant.

## Exceptions

None.

## Notes

The capacity is fixed for the life of the cache. A capacity of 0 keeps nothing: every `put` inserts its entry and
evicts it. A weighted cache of `SIZE_MAX` is bounded by nothing a program can put; an unweighted cache's map is made
for its capacity when it is built, so its capacity is bounded by memory first
([README](README.md), the paragraph on the capacity in effect).

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <cstdint>

using namespace sgcl;

int main() {
    concurrent::cache<int, int> numbers(100);
    println("{}", numbers.capacity());

    concurrent::cache<int, int> none(0);
    none.put(1, 1);
    println("{} {} {}", none.capacity(), none.size(), none.get(1).has_value());

    concurrent::cache<int, string>::options o;
    o.weight = [](const int&, const string& text) { return text.size(); };
    concurrent::cache<int, string> texts(SIZE_MAX, o);  // weighted: no bound a program reaches
    texts.put(1, "one");
    println("{} {} {}", texts.capacity(), texts.capacity() == INT64_MAX, texts.weight());
}
```

Output:

```text
100
0 0 false
9223372036854775807 true 3
```

## See also

- [size](size.md): the number of entries
- [(constructor)](cache.md): sets the capacity
- [sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>](README.md)
