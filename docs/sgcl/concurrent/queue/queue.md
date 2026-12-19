[sgcl](../../README.md) › [concurrent](../README.md) › [queue](README.md)

# sgcl::concurrent::queue\<T\>::queue

```cpp
queue() noexcept;                       // (1)
queue(const queue&) = delete;           // (2)
template<std::ranges::input_range R>
explicit queue(R&& r);                  // (3)
```

1. An empty queue: one node on the managed heap whose element is taken, addressed by the head and the tail.
2. The queue is not copyable, and not movable: a structure shared by threads has one place.
3. The elements of the range `r` enqueued in its order, on the thread that makes the queue, before anyone shares it;
   the end of `r` may be a sentinel of another type than its iterator. Takes part when a `T` is made of the
   elements of `r`.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range the elements are made from |

## Complexity

- (1) Constant: one allocation.
- (3) Linear in the size of `r`: a node each.

## Exceptions

- (1) None.
- (3) What the construction of `T` from an element of `r` throws, and the iteration of `r`; the elements
  pushed before it are destroyed with the container.

## Notes

The first node is the one the head and the tail stand on until the first push links another after it. It is a
managed object like every node of the list: once the head has passed it, it links to itself and is the
collector's.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <type_traits>

using namespace sgcl;

struct Pipeline {
    concurrent::queue<string> lines;  // a member of a managed object
};

int main() {
    concurrent::queue<int> numbers;  // on the stack
    tracked_ptr pipeline = make_tracked<Pipeline>();

    println("{} {}", numbers.empty(), pipeline->lines.empty());
    println("{}", std::is_copy_constructible_v<concurrent::queue<int>>);
}
```

Output:

```text
true true
false
```

## See also

- [push](push.md), [emplace](emplace.md): append an element
- [sgcl::concurrent::queue\<T\>](README.md)
