[sgcl](../../README.md) › [core](../README.md) › [expiry_queue](README.md)

# sgcl::expiry_queue\<T\>::expiry_queue

```cpp
expiry_queue() noexcept;                        // (1)
expiry_queue(expiry_queue&& other) noexcept;    // (2)
expiry_queue(const expiry_queue&) = delete;     // (3)
```

Constructs a queue.

1. An empty queue: its container, a managed object of 40 bytes, is made here.
2. Takes the container of `other` over, with what `other` took from it and has not handed out yet; `other` is left
   a new empty queue, as a default-constructed one, and watches nothing.
3. A queue is not copied.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the queue whose container is taken over |

## Complexity

Constant.

## Exceptions

None.

## Notes

The queue holds its container by tracked pointers, so it lives where a `tracked_ptr` may: on a stack or inside a
managed object, never in `new`/`malloc` memory, a `std` container, a global or a plain coroutine frame.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <type_traits>

using namespace sgcl;

struct Texture {
    int id;
};

struct Cache {
    expiry_queue<Texture> evicted;  // inside a managed object
};

// Run on a thread of its own: no word of the object stays on main's stack
static void watch_one(expiry_queue<Texture>& queue) {
    tracked_ptr texture = make_tracked<Texture>(1);
    queue.watch(texture);
}

int main() {
    expiry_queue<Texture> local;  // on a stack
    tracked_ptr cache = make_tracked<Cache>();
    thread([&] { watch_one(local); }).join();

    expiry_queue<Texture> moved = std::move(local);  // the observation goes with the container
    collector::force_collect(true);  // optional, for the demonstration
    println("{} {} {}", moved.empty(), local.empty(), cache->evicted.empty());
    println("{}", std::is_copy_constructible_v<expiry_queue<Texture>>);
}
```

Output:

```text
false true true
false
```

## See also

- [operator=](operator_assign.md): takes the container of another queue over
- [watch](watch.md): watches an object
- [sgcl::expiry_queue\<T\>](README.md)
