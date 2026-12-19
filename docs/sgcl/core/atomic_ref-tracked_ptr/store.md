[sgcl](../../README.md) › [core](../README.md) › [atomic_ref](../atomic_ref.md) › [tracked_ptr](README.md)

# sgcl::atomic_ref\<tracked_ptr\<T\>\>::store

```cpp
void store(std::nullptr_t, const std::memory_order m = std::memory_order_seq_cst) noexcept;    // (1)
void store(const tracked_ptr<T>& p,                                                            // (2)
           const std::memory_order m = std::memory_order_seq_cst) noexcept;
```

Replaces the pointer viewed. The old object lives on for whoever holds it; the store carries the write barrier.

1. With null.
2. With the object `p` holds, read once at the call: `p` holds it until the store has published it, so `p` is
   the caller's own (a local, a parameter, a temporary, a member of an object the caller holds, a value loaded from
   an atomic), never a pointer another thread may write meanwhile, which is loaded first. `p` may be the very
   `tracked_ptr` this view refers to while no other thread writes it meanwhile: the object it held at the call is
   stored; a word other threads write is loaded first: `r.store(r.load())`.

A `unique_ptr`, what [make_tracked](../make_tracked.md) returns, is stored as the `tracked_ptr` it converts to: its
object leaves the unique state on that temporary, before the word holds it, and is the collector's from here on; the
`unique_ptr` is null after. There is no store of a `unique_ptr` as such.

## How it works

(2) reads the object `p` holds once and writes it into the word with the write barrier, as the assignment of one
`tracked_ptr` to another does: nothing is allocated and no pointer is made for the call.

A `unique_ptr`'s object is released on the `tracked_ptr` the call converts it to, a temporary of the caller's frame that
no other thread reaches, and only then stored: with an order of release or stronger, a thread that loads the word
meanwhile finds either the object before or this one with its release complete, never an object still leaving its
`unique_ptr`. That costs the release, the store of a `tracked_ptr` as above, and the temporary's destruction, which
clears its word: about 30 instructions and a few cycles more than a plain `tracked_ptr`'s assignment from a
`unique_ptr`, which releases the object on its own word.

## Parameters

| Parameter | Description |
|---|---|
| `p` | the pointer stored |
| `m` | the memory order, as for `std::atomic_ref::store`; one weaker than release: see Notes |

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Notes

An order weaker than `std::memory_order_release` is kept as given: it is the caller's deliberate choice, and the caller
orders the store itself. Such a store may reach other threads, the collector among them, after the caller's later
stores, so the caller's stores are followed by a release fence, `std::atomic_thread_fence(std::memory_order_release)`,
before the last other holder of the stored object goes (a local leaving its scope, a temporary destroyed) and before the
word, or the object holding it, is published. Without the fence a collection may find the object neither in the word,
not yet visible, nor in its holder, already gone, and reclaim it while the word points to it. With such an order the
stored pointer is a `tracked_ptr` the caller holds until after its fence, never a `unique_ptr` or another temporary
passed to the call: that temporary is gone at the end of the call's full expression, before any fence of the caller, and
another thread may load the object while it is still leaving its `unique_ptr`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Slot {
    tracked_ptr<int> value;
};

int main() {
    tracked_ptr slot = make_tracked<Slot>();
    atomic_ref(slot->value).store(make_tracked<int>(1));  // a unique_ptr, made a tracked_ptr
    tracked_ptr two = make_tracked<int>(2);
    atomic_ref(slot->value).store(two, std::memory_order_release);  // from a tracked_ptr
    println("{}", *slot->value);
    atomic_ref(slot->value).store(nullptr);
    println("{}", slot->value == nullptr);
}
```

Output:

```text
2
true
```

## See also

- [load, operator tracked_ptr\<T\>](load.md): reads the pointer
- [exchange](exchange.md): replaces it and returns the old one
- [sgcl::atomic_ref\<tracked_ptr\<T\>\>](README.md)
