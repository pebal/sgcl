[sgcl](../../README.md) › [core](../README.md) › [expiry_queue](README.md)

# sgcl::expiry_queue\<T\>::clear

```cpp
void clear() noexcept;
```

Drops every observation and every expired weak pointer not handed out yet: the queue lets go of its container and
makes a new one. Nothing is called and no object's life changes, since nothing was kept alive for the queue. The old
container and its nodes are freed by the next cycle that finds them unreachable. Weak pointers handed out before stay
the program's, expired and equal to their objects' other weak pointers. The queue watches again from the next
[watch()](watch.md).

## Parameters

None.

## Return value

None.

## Complexity

Constant: one managed allocation of 40 bytes, the new container.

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
static void watch_dropped(expiry_queue<Texture>& gone, int count) {
    for (int id : range(count)) {
        tracked_ptr texture = make_tracked<Texture>(id);
        gone.watch(texture);
    }
}

int main() {
    expiry_queue<Texture> gone;
    thread([&] { watch_dropped(gone, 3); }).join();
    collector::force_collect(true);  // optional, for the demonstration
    println("{}", gone.empty());  // expired, waiting

    gone.clear();  // nothing is called
    println("{} {}", gone.empty(), gone.drain([](const weak_ptr<Texture>&) {}));

    thread([&] { watch_dropped(gone, 2); }).join();
    collector::force_collect(true);  // optional, for the demonstration
    println("{}", gone.drain([](const weak_ptr<Texture>&) {}));
}
```

Output:

```text
false
true 0
2
```

## See also

- [drain](drain.md): hands out what expired
- [operator=](operator_assign.md): lets go of the container too, and takes another over
- [sgcl::expiry_queue\<T\>](README.md)
