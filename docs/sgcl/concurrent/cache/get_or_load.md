[sgcl](../../README.md) › [concurrent](../README.md) › [cache](README.md)

# sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>::get_or_load

```cpp
template<class F>
auto get_or_load(const Key& key, F load);
```

The value of `key`, loaded by `load()` when it is absent or stale, for a task: Caffeine's `get(key, loader)`. One
load per key at a time: the first caller that misses runs it, every caller of the key that comes while it runs waits
for it with `co_await`, holding no thread, and all get its value, which is put in the cache before they get it. With
`refresh_after` in the [options](../cache-options.md), an entry older than that (and fresh for the time to live) is
returned at once, and loaded again in the background, unless a load of the key runs already; its value replaces the
entry, its failure leaves the old one.

The value loaded is put as by [put](put.md): with a weight function, a value heavier than the whole capacity is not
put, the entry under the key is erased and nothing else changes, and every caller of that load still gets the value;
a refresh that loads such a value erases the entry it was to replace.

`load` is a function or a coroutine function of no arguments, giving `T`, `expected<T, E>`, or a task of either. The
call gives `async::task<T>`, or `async::task<expected<T, E>>` for a load that gives an `expected`: an error puts
nothing in the cache and goes to every caller of that load; an exception is rethrown to every one of them. The load
is copied for a refresh in the background.

The member needs [sgcl/async.h](../../async/README.md), which defines it: the async module is built over this one, so
the cache's header declares the load and the async module's header gives its body.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key |
| `load` | what makes the value of the key |

## Return value

A task of the value, or of the load's `expected`; `co_await` it in a task, `.wait()` it on a thread.

## Complexity

A hit: a `get` and the task's frame. A miss: an insertion into the table of the loads in flight, the load, a `put`
(for a value heavier than the capacity, the erasure of the key's entry), and the wake of the waiters.

## Exceptions

What `load` throws, from the task of every caller of that load; and what the copy of `T` throws. A throw in the task
that loads, after the load or in the copy of the value for the callers waiting, is what every caller of that load
gets, and the next call of the key loads again. So too when the task that loads is abandoned, collected while its
load waits: the callers waiting for it get a `std::runtime_error`, "sgcl::async: the promise was left unset by the
code that took it over", and the next call of the key loads again. An abandoned refresh in the background ends the same way: the
next call that finds the entry stale refreshes it again.

## Notes

A refresh runs after the call returns: the cache must live until it ends, which a cache shared by tasks does in the
managed object that holds it. A debug build asserts at the cache's end, when its owner destroys it, that no refresh
runs; a cache the collector destroys together with the frame of an abandoned refresh is left out of the check.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Site {
    concurrent::cache<int, string> pages{100};
    atomic<int> loads = 0;
};

async::task<string> page(tracked_ptr<Site> site, int id) {
    co_return co_await site->pages.get_or_load(id, [site, id]() -> async::task<string> {
        ++site->loads;
        co_await async::yield();  // the fetch
        co_return "page " + to_string(id);
    });
}

int main() {
    tracked_ptr site = make_tracked<Site>();
    vector<async::task<string>> readers;
    for (int i : range(8)) {
        readers.push_back(async::spawn(page(site, 1)));
    }
    for (auto& r : readers) {
        r.wait();
    }
    println("{}, {} load", *site->pages.get(1), site->loads.load());
}
```

Output:

```text
page 1, 1 load
```

## See also

- [get_or_compute](get_or_compute.md): the same for a thread, a computation that may run twice
- [cache-options](../cache-options.md): `refresh_after`
- [sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>](README.md)
