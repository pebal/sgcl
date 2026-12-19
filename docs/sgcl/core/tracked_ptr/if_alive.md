[sgcl](../../README.md) › [core](../README.md) › [tracked_ptr](README.md)

# sgcl::tracked_ptr\<T\>::if_alive

```cpp
tracked_ptr if_alive() const noexcept;
```

For destructors. Returns a copy of the pointer, or null when its target is dying in the same sweep as the object
being destroyed. An object dies together with everything reachable only from it, in no particular order and on
several threads, so a `tracked_ptr` member of a dying object may point at an object destroyed already, and the
collector does not null such members beforehand. Outside a sweep, `if_alive()` is a plain copy: a `tracked_ptr` in a
live object points at a live object.

## How it works

Outside a sweep `if_alive()` is a plain copy after one thread-local load and a test; in a sweep it also reads the
target's page and returns null for a target the same sweep frees. The copy made in a sweep does not register the sweeping thread (the
collector's own or one of its helpers) with the collector, nor does any `tracked_ptr` a destructor makes there: the
sweep never overlaps a cycle (the next one starts only after every sweeping thread is done), so nothing on that
stack has to be a root. Registered, such a thread stayed a mutator for good, and every later cycle scanned its stack,
whose dead frames kept garbage alive. A write barrier taken there costs what it costs elsewhere. An allocation in a
destructor still registers the thread.

## Parameters

None.

## Return value

A copy of the pointer when its target lives, null when the target dies in the same sweep or the pointer is null.

## Complexity

Constant.

## Exceptions

None.

## Notes

A pointer to a dying object is never handed out; a live one may be used and stored freely, in the middle of a sweep
too ([Pointer maps](../../../garbage_collector/overview.md#pointer-maps); [The rules](../README.md#the-rules), 5).
A destructor reads its `unique_ptr` members freely: what they own is not garbage of the sweep.

`if_alive()` is the read of a peer that the checks of a build with assertions accept. In a destructor the collector
runs, a copy, a move or an assignment of the member itself, or `*` and `->` on it, asserts when the peer dies in the
same sweep, and anywhere a copy of a pointer whose object is gone (destroyed, or collected) asserts
([The rules](../README.md#the-rules), 5). [get](get.md) is not checked: it raises no state, and the memory of a
child that dies in the same sweep stays valid until the sweep ends, so a destructor may read through it a child that
nothing else destroys. A build without assertions makes none of these checks.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Peer {
    int id;
};

struct Holder {
    ~Holder() {
        if (tracked_ptr p = peer.if_alive()) {
            println("holder {}: peer {} lives", id, p->id);
        } else {
            println("holder {}: the peer dies with it", id);
        }
    }
    int id;
    tracked_ptr<Peer> peer;
};

int main() {
    tracked_ptr shared = make_tracked<Peer>(1);
    tracked_ptr first = make_tracked<Holder>(1, shared);
    tracked_ptr second = make_tracked<Holder>(2, make_tracked<Peer>(2));

    first = nullptr;
    collector::force_collect(true);  // optional, for the demonstration: the cycle runs ~Holder
    second = nullptr;
    collector::force_collect(true);
    println("peer {} still here", shared->id);
}
```

Output:

```text
holder 1: peer 1 lives
holder 2: the peer dies with it
peer 1 still here
```

## See also

- [weak_ptr](../weak_ptr/README.md): a pointer that keeps nothing alive
- [collector](../collector/README.md): `force_collect`
- [sgcl::tracked_ptr\<T\>](README.md)
