[sgcl](../../README.md) › [core](../README.md) › [expiry_queue](README.md)

# sgcl::expiry_queue\<T\>::drain

```cpp
template<class F>
size_type drain(F&& f);
```

Calls `f` with every expired weak pointer not handed out yet, oldest first, each handed out before its call, and
returns how many. `f` is any callable that takes a `const weak_type&`; the queue does not keep it. The objects leave
in the order of the cycles that swept them; the objects of one cycle in the order of their nodes in memory, which is
not the order of `watch()`.

`f` runs on the thread that calls `drain()`, at that moment. It gets the weak pointer, expired: its object is dead, no
`lock()` of any weak pointer returns it, and the weak pointer is the key that erases what the program kept for the
object. The publication stands before the sweep: while the cycle that published the object sweeps, `f` may run
before the object's destructor has; it relies on nothing the destructor does. `f` may watch, pop or drain the same
queue: what it pops is handed out to it and not to this drain.

## Parameters

| Parameter | Description |
|---|---|
| `f` | what to call with each expired weak pointer |

## Return value

The number of weak pointers handed out to `f`.

## Complexity

Linear in the weak pointers handed out, plus the calls of `f`.

## Exceptions

What `f` throws. The weak pointer `f` was given has been handed out; the ones the drain had not reached stay for a
later call.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Connection {
    int id;
};

// A function of its own for each watched object: the program's map keyed by the weak pointer
struct Cleanups {
    using cleanup = function<void()>;
    map<weak_ptr<Connection>, cleanup> on_gone;
    expiry_queue<Connection> gone;

    void watch(const tracked_ptr<Connection>& connection, cleanup f) {
        on_gone.try_emplace(weak_ptr<Connection>(connection), std::move(f));
        gone.watch(connection);
    }

    size_t run() {
        return gone.drain([this](const weak_ptr<Connection>& expired) {
            auto it = on_gone.find(expired);
            cleanup f = std::move(it->second);
            on_gone.erase(it);  // before the call: f may watch again
            f();
        });
    }
};

// Run on a thread of its own: no word of the objects stays on main's stack
static void connect(Cleanups& cleanups, vector<int>& log) {
    for (int id : range(1, 4)) {
        tracked_ptr connection = make_tracked<Connection>(id);
        cleanups.watch(connection, [&log, id] { log.push_back(id * 100); });  // never the object
    }
}

int main() {
    Cleanups cleanups;
    vector<int> log;
    thread([&] { connect(cleanups, log); }).join();
    println("{}", cleanups.run());  // no cycle has found anything yet

    collector::force_collect(true);  // optional, for the demonstration
    size_t count = cleanups.run();
    log.sort();  // inside one cycle the order is the nodes' order in memory
    println("{} {} {}", count, log, cleanups.on_gone.size());
}
```

Output:

```text
0
3 [100, 200, 300] 0
```

## See also

- [pop](pop.md): one at a time
- [watch](watch.md): watches an object
- [sgcl::expiry_queue\<T\>](README.md)
