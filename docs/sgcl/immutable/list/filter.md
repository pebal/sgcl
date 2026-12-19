[sgcl](../../README.md) › [immutable](../README.md) › [list](README.md)

# sgcl::immutable::list\<T\>::filter

```cpp
template<class Pred>
list filter(Pred pred) const noexcept(/* see below */);
```

Returns the elements `pred` accepts, in their order; this list is unchanged. `pred` is called once with each element, in
order (twice for those before the last one left out: once to find it, once to build the cells before it). The cells
after the last element left out are shared; the ones before it are made anew for the elements kept. The result is this
list itself when `pred` accepts every element.

## Parameters

| Parameter | Description |
|---|---|
| `pred` | a predicate of an element, `bool(const T&)` |

## Return value

The list of the elements `pred` accepts.

## Complexity

Linear in `size()`.

## Exceptions

What `pred` and the copy of `T` throw; none when both are noexcept. No list is made then.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::list<int> l = {1, 2, 3, 4, 5};
    println("{}", l.filter([](int x) { return x != 2; }));
}
```

Output:

```text
[1, 3, 4, 5]
```

## See also

- [update_if](update_if.md): new values for the elements a predicate accepts
- [sgcl::immutable::list\<T\>](README.md)
