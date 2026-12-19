[sgcl](../../README.md) › [concurrent](../README.md) › [stack](README.md)

# sgcl::concurrent::stack\<T\>::stack

```cpp
stack() noexcept;                       // (1)
stack(const stack&) = delete;           // (2)
template<std::ranges::input_range R>
explicit stack(R&& r);                  // (3)
```

1. An empty stack: a null head. Nothing is allocated.
2. The stack is not copyable, and not movable: a structure shared by threads has one place.
3. The elements of the range `r` pushed in its order, the last on top, on the thread that makes the stack, before
   anyone shares it; the end of `r` may be a sentinel of another type than its iterator. Takes part when a `T` is
   made of the elements of `r`.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range the elements are made from |

## Complexity

- (1) Constant.
- (3) Linear in the size of `r`: a node each.

## Exceptions

- (1) None.
- (3) What the construction of `T` from an element of `r` throws, and the iteration of `r`; the elements
  pushed before it are destroyed with the container.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <type_traits>

using namespace sgcl;

struct Worker {
    concurrent::stack<string> tasks;  // a member of a managed object
};

int main() {
    concurrent::stack<int> numbers;  // on the stack
    tracked_ptr worker = make_tracked<Worker>();

    println("{} {}", numbers.empty(), worker->tasks.empty());
    println("{}", std::is_copy_constructible_v<concurrent::stack<int>>);
}
```

Output:

```text
true true
false
```

## See also

- [push](push.md), [emplace](emplace.md): put an element on the top
- [sgcl::concurrent::stack\<T\>](README.md)
