[sgcl](../../README.md) › [core](../README.md) › [atomic](../atomic.md) › [tracked_ptr](README.md)

# sgcl::atomic\<tracked_ptr\<T\>\>::operator=

```cpp
std::nullptr_t operator=(std::nullptr_t) noexcept;     // (1)
void operator=(unique_ptr<T>&& p) noexcept;            // (2)
value_type operator=(const value_type& p) noexcept;    // (3)
atomic& operator=(const atomic&) = delete;             // (4)
```

Stores a pointer, as `store` with `std::memory_order_seq_cst`.

1. `store(nullptr)`.
2. `store(std::move(p))`, the store of the `tracked_ptr` `p` converts to: the object of `p` leaves the unique state
   on that temporary, before the word holds it, and is the collector's from here on; `p` is null after.
3. `store` of a copy of `p` made first: `p` is read once, at the call, and the copy is stored and returned, so
   the result is the pointer stored, whatever `p` holds after the store. `p` is the caller's own (a local, a
   parameter, a temporary, a member of an object the caller holds, a value loaded from an atomic), never a
   pointer another thread may write meanwhile, which is loaded first.
4. An atomic is not assignable from another.

Unlike the `operator=` of `std::atomic`, the store of a `unique_ptr` returns nothing: the object it held is no
longer its to return.

## Parameters

| Parameter | Description |
|---|---|
| `p` | the pointer stored |

## Return value

- (1) `nullptr`.
- (2) None.
- (3) The pointer stored: the value `p` held at the call.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    atomic<tracked_ptr<int>> a;
    a = make_tracked<int>(1);  // a store
    tracked_ptr<int> p = a;  // a load, seq_cst
    a = nullptr;
    println("{} {}", *p, a.load() == nullptr);
}
```

Output:

```text
1 true
```

## See also

- [store](store.md): the same with a memory order
- [load, operator tracked_ptr\<T\>](load.md): the read
- [sgcl::atomic\<tracked_ptr\<T\>\>](README.md)
