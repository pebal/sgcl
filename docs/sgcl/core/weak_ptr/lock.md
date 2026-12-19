[sgcl](../../README.md) › [core](../README.md) › [weak_ptr](README.md)

# sgcl::weak_ptr\<T\>::lock

```cpp
pointer_type lock() const noexcept;
```

Returns the object as a `tracked_ptr`, held from then on, or null when the cell has expired, is blocked by a cycle
that has not settled, or there is none. Never a dangling pointer, never a destroyed object.

## How it works

A cell read with the expiry bit has expired for good, and one read with a cycle's block is undecided; for both null
is returned at once. Otherwise the object is held by the thread's hazard pointer and the cell is read once more: a
word that changed meanwhile gives null; the same word gives the object, and the `tracked_ptr` is built, its write
barrier giving the object the state a copy of a pointer gives. A cycle whose marking has found everything blocks the
cell of an object it did not reach and then reads the threads' hazard pointers: either it finds this lock's hazard
and marks the object, with all it holds, or the lock's second read finds the block and returns null. When the
marking finds nothing more, each blocked cell is settled: expired where the object is still unmarked, its address
back where a lock took it back. So a `lock()` that returns the object leaves this `weak_ptr` and its copies holding
it, until a later cycle finds it unreachable. A null is final only when [expired](expired.md) says so: a null at a
block whose object another `lock()` took back is followed by the object once the cycle has settled.

No allocation, no wait, no system call, no store into the cell. Between the object becoming unreachable and the cycle
that notices, `lock()` still returns it.

## Parameters

None.

## Return value

A `tracked_ptr<T>` to the object; null for an empty or expired `weak_ptr`; null also while a cycle that found the
object unreachable has not settled. The last null is not final: when `expired()` is false, a later `lock()` may
return the object. A program that must tell "gone" from "not now" asks `expired()`.

## Complexity

Constant.

## Exceptions

None.

## Notes

Go's `weak.Pointer` has one answer where this has two: its `Value` "returns nil if the value pointed to by the
original pointer was reclaimed", and a nil is final. Here a null with `expired()` true is final, as Go's; a null with
`expired()` false is the moment a cycle found the object unreachable while another `lock()` was taking it back, and
it lasts until that cycle settles.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Item {
    int value = 1;
};

int main() {
    tracked_ptr item = make_tracked<Item>();
    weak_ptr cached = item;
    if (tracked_ptr p = cached.lock()) {  // the object, held by p
        p->value = 2;
    }
    println("{} {}", item->value, weak_ptr<Item>().lock() == nullptr);
}
```

Output:

```text
2 true
```

## See also

- [expired](expired.md): checks whether the cell has expired
- [sgcl::weak_ptr\<T\>](README.md)
