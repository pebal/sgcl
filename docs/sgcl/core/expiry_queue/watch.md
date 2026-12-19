[sgcl](../../README.md) › [core](../README.md) › [expiry_queue](README.md)

# sgcl::expiry_queue\<T\>::watch

```cpp
void watch(const tracked_ptr<T>& object) noexcept;
```

Watches `object`: a node of 16 bytes is made for it and let go of. Nothing is kept alive and the queue keeps no table
of what it watches. A null `object` makes no node. A pointer to a derived class, or a `root_ptr<T>`, converts at the
call.

When the cycle that finds the object unreachable has settled the object's weak pointers, it hands the node to the
queue, and [pop()](pop.md) or [drain()](drain.md) hands it out as an expired weak pointer of the object. Watched
twice, the object is handed out twice; watched by two queues, once by each; every weak pointer handed out for it is
equal to the others and to every expired weak pointer of the object. A watch is not withdrawn.

`watch()` may be called from any threads at once, also while another thread reads the queue and while a cycle runs.
An object watched while a cycle runs survives that cycle, as a copy of its pointer would make it, and is handed out by
the next cycle that finds it unreachable; the queue's container survives that cycle too, so a `clear()` right after
the call drops the observation with the rest.

## Parameters

| Parameter | Description |
|---|---|
| `object` | the object to watch |

## Return value

None.

## Complexity

Constant: one managed allocation of 16 bytes and the tests a copy of a pointer makes of two states, the queue's
container's and the object's ([How it works](README.md#how-it-works)). Every
cycle then reads the node once, for as long as the object and the queue live: a full collection costs about 8 ns more
a watched object ([How it works](README.md#how-it-works)).

## Exceptions

None.

## Notes

`watch()` gives the object and the queue's container the state a copy of a pointer gives, so a build with assertions
checks the call as it checks a copy: in a destructor the collector runs, watching an object that dies in the same
sweep, or through a queue whose container dies in it (a queue of the dying object, whose members rule 5 keeps the
destructor from using), stops the program,
and on every thread so does watching a dangling object, destroyed or with its slot free
([The rules](../README.md#the-rules), 5). An object a `unique_ptr` owns is not watched (an assertion says so).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Texture {
    int id;
};

// Run on a thread of its own: no word of the objects stays on main's stack
static void watch_twice(expiry_queue<Texture>& a, expiry_queue<Texture>& b) {
    tracked_ptr texture = make_tracked<Texture>(1);
    a.watch(texture);
    a.watch(texture);
    b.watch(texture);
    a.watch(nullptr);  // no node
}

int main() {
    expiry_queue<Texture> a;
    expiry_queue<Texture> b;
    thread([&] { watch_twice(a, b); }).join();

    collector::force_collect(true);  // optional, for the demonstration
    weak_ptr<Texture> first = a.pop();
    weak_ptr<Texture> second = a.pop();
    weak_ptr<Texture> third = b.pop();
    println("{} {} {}", first.expired(), first == second, second == third);
    println("{} {}", a.empty(), b.empty());
}
```

Output:

```text
true true true
true true
```

## See also

- [pop](pop.md), [drain](drain.md): hand out what expired
- [weak_ptr](../weak_ptr/README.md): what is handed out
- [sgcl::expiry_queue\<T\>](README.md)
