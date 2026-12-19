[sgcl](../../README.md) › [core](../README.md) › [expiry_queue](README.md)

# sgcl::expiry_queue\<T\>::operator=

```cpp
expiry_queue& operator=(expiry_queue&& other) noexcept;    // (1)
expiry_queue& operator=(const expiry_queue&) = delete;     // (2)
```

1. Lets go of the container this queue held, as `clear()` does: what it watched is no longer observed and what
   expired and was not handed out is dropped, nothing called; then takes the container of `other` over, with what
   `other` took from it and has not handed out yet. `other` is left a new empty queue. An assignment to itself does
   nothing.
2. A queue is not copied.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the queue whose container is taken over |

## Return value

`*this`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Texture {
    int id;
};

// Run on a thread of its own: no word of the objects stays on main's stack
static void watch_two(expiry_queue<Texture>& a, expiry_queue<Texture>& b) {
    tracked_ptr first = make_tracked<Texture>(1);
    tracked_ptr second = make_tracked<Texture>(2);
    a.watch(first);
    b.watch(second);
}

int main() {
    expiry_queue<Texture> a;
    expiry_queue<Texture> b;
    thread([&] { watch_two(a, b); }).join();
    a = std::move(b);  // texture 1's observation dropped, texture 2's taken over

    collector::force_collect(true);  // optional, for the demonstration
    println("{} drained from a, {} from b", a.drain([](const weak_ptr<Texture>&) {}),
            b.drain([](const weak_ptr<Texture>&) {}));
}
```

Output:

```text
1 drained from a, 0 from b
```

## See also

- [clear](clear.md): drops every observation
- [(constructor)](expiry_queue.md): takes the container of another queue over
- [sgcl::expiry_queue\<T\>](README.md)
