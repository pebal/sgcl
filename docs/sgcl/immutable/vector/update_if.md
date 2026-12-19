[sgcl](../../README.md) › [immutable](../README.md) › [vector](README.md)

# sgcl::immutable::vector\<T\>::update_if

```cpp
template<class Pred, class F>
vector update_if(Pred pred, F f) const;
```

Returns the vector with `f(element)` in place of every element `pred` accepts; this vector is unchanged. `pred` is called
once with each element, in order, and `f` once with each element it accepts. The shape of the trie stays: the leaves
holding a changed element and the branches above them are copied, every other subtree shared, and the result is this
vector itself when `pred` accepts none.

## Parameters

| Parameter | Description |
|---|---|
| `pred` | a predicate of an element, `bool(const T&)` |
| `f` | the new element in place of an accepted one, `T(const T&)` |

## Return value

The vector of the same size with the new elements.

## Complexity

Linear in `size()`: one call of `pred` per element and one of `f` per accepted one.

## Exceptions

What `pred`, `f` and the copy of `T` throw. No vector is made then.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::vector<int> v = {1, 2, 3, 4, 5, 6};
    println("{}", v.update_if([](int x) { return x > 4; }, [](int x) { return -x; }));
}
```

Output:

```text
[1, 2, 3, 4, -5, -6]
```

## See also

- [update](update.md): a function of the element at one position
- [filter](filter.md): the elements a predicate accepts
- [sgcl::immutable::vector\<T\>](README.md)
