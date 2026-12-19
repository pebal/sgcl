[sgcl](../../README.md) › [immutable](../README.md) › [list](README.md)

# sgcl::immutable::list\<T\>::update_if

```cpp
template<class Pred, class F>
list update_if(Pred pred, F f) const;
```

Returns the list with `f(element)` in place of every element `pred` accepts; this list is unchanged. The cells after the
last changed element are shared, the ones before it made anew. `pred` is called once with each element to find the last
one it accepts, and again with those before it; `f` once with each accepted element. The result is this list itself
when `pred` accepts none.

## Parameters

| Parameter | Description |
|---|---|
| `pred` | a predicate of an element, `bool(const T&)` |
| `f` | the new element in place of an accepted one, `T(const T&)` |

## Return value

The list of the same size with the new elements.

## Complexity

Linear in `size()`.

## Exceptions

What `pred`, `f` and the copy of `T` throw. No list is made then.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::list<int> l = {1, 2, 3, 4, 5};
    println("{}", l.update_if([](int x) { return x < 3; }, [](int x) { return x * 100; }));
}
```

Output:

```text
[100, 200, 3, 4, 5]
```

## See also

- [filter](filter.md): the elements a predicate accepts
- [sgcl::immutable::list\<T\>](README.md)
