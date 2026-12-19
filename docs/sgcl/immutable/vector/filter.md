[sgcl](../../README.md) › [immutable](../README.md) › [vector](README.md)

# sgcl::immutable::vector\<T\>::filter

```cpp
template<class Pred>
vector filter(Pred pred) const noexcept(/* see below */);
```

Returns the elements `pred` accepts, in their order; this vector is unchanged. `pred` is called once with each element,
in order. A leaf whose elements `pred` accepts all is kept, and so is every subtree without a leaf that lost one; the
leaves that lost elements are made anew and the branches above them become relaxed. The result is this vector itself
when `pred` accepts every element.

## Parameters

| Parameter | Description |
|---|---|
| `pred` | a predicate of an element, `bool(const T&)` |

## Return value

The vector of the elements `pred` accepts.

## Complexity

Linear in `size()`: one call of `pred` per element; copied are the leaves that lost elements and the branches above them.

## Exceptions

What `pred` and the copy of `T` throw; none when both are noexcept. No vector is made then.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::vector<int> v = {1, 2, 3, 4, 5, 6};
    println("{}", v.filter([](int x) { return x % 2 == 0; }));
    println("{}", v.filter([](int) { return true; }) == v);
}
```

Output:

```text
[2, 4, 6]
true
```

## See also

- [update_if](update_if.md): new values for the elements a predicate accepts
- [erase](erase.md): the vector without some elements
- [sgcl::immutable::vector\<T\>](README.md)
