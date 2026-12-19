[sgcl](../../README.md) › [immutable](../README.md) › [map](README.md)

# sgcl::immutable::map\<Key, T, Hash, KeyEqual\>::update_if

```cpp
template<class Pred, class F>
map update_if(Pred pred, F f) const;
```

Returns the map with `f(value)` in place of the value of every element `pred` accepts; this map is unchanged. `pred` is
called once with each element (a pair), `f` once with the value of each element it accepts. The keys stay, and so does
the shape of the trie: the nodes holding a changed element and the paths above them are copied, every other node
shared, and the result is this map itself when `pred` accepts none.

## Parameters

| Parameter | Description |
|---|---|
| `pred` | a predicate of an element, `bool(const value_type&)` |
| `f` | the new value of an accepted element, `T(const T&)` |

## Return value

The map with the new values.

## Complexity

Linear in `size()`: one call of `pred` per element and one of `f` per accepted one.

## Exceptions

What `pred`, `f` and the copy of `value_type` throw. No map is made then.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::map<string, int> m = {{"a", 1}, {"b", 2}, {"c", 3}};
    auto m2 = m.update_if([](const auto& e) { return e.first != "a"; }, [](int v) { return v * 10; });
    println("{} {} {}", m2.at("a"), m2.at("b"), m2.at("c"));
}
```

Output:

```text
1 20 30
```

## See also

- [update](update.md): a function of the value under one key
- [filter](filter.md): the elements a predicate accepts
- [sgcl::immutable::map\<Key, T, Hash, KeyEqual\>](README.md)
