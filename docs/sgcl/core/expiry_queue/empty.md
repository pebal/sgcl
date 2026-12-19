[sgcl](../../README.md) › [core](../README.md) › [expiry_queue](README.md)

# sgcl::expiry_queue\<T\>::empty

```cpp
bool empty() const noexcept;
```

Checks whether no expired weak pointer waits to be handed out. What the queue watches does not count: a queue that
watches objects still alive is empty. What a cycle still running publishes a moment later is seen by the next call.
`empty()` belongs to the thread that reads the queue, with [pop()](pop.md) and [drain()](drain.md).

## Parameters

None.

## Return value

`true` when no expired weak pointer waits, `false` otherwise.

## Complexity

Constant: one read of a word.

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

// Run on a thread of its own: no word of the object stays on main's stack
static void watch_one(expiry_queue<Texture>& gone) {
    tracked_ptr texture = make_tracked<Texture>(1);
    gone.watch(texture);
}

int main() {
    expiry_queue<Texture> gone;
    tracked_ptr kept = make_tracked<Texture>(0);
    gone.watch(kept);
    println("{}", gone.empty());  // watching a live object

    thread([&] { watch_one(gone); }).join();
    collector::force_collect(true);  // optional, for the demonstration
    println("{}", gone.empty());

    gone.pop();
    println("{}", gone.empty());
}
```

Output:

```text
true
false
true
```

## See also

- [pop](pop.md): the oldest expired weak pointer
- [sgcl::expiry_queue\<T\>](README.md)
