[sgcl](../../README.md) › [async](../README.md) › [pool](../pool/README.md)

# sgcl::async::pool\<T\>::lease

```cpp
#include <sgcl/async/pool.h>   // or <sgcl/async.h>

namespace sgcl::async {
    template<class T>
    class pool {
    public:
        class lease;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::pool<T>::lease` is a resource out of a [pool](../pool/README.md), what [get](../pool/get.md) gives: the
resource itself, held in the lease, reached with `*` and `->`, and given back to the pool when the lease ends. A
resource found broken is [discarded](discard.md): dropped at once and its place in the pool freed, so the next get
makes a new one.

## Rules

- A lease is move-only: a move hands the resource over, and the lease moved from holds nothing
  ([operator bool](operator_bool.md) says so). A move whose move of `T` throws leaves the resource in the lease moved
  from, which gives it back when it ends.
- The end of a lease gives its resource back, or drops it when the pool is closed, the resource too old or the idle
  ones at `max_idle`; either way its place in the pool is freed and a get waiting goes on.
- A lease the collector ends (a local of an abandoned task, a member of garbage) gives back a resource of plain
  data. A resource that can hold a tracked word it drops there and then, its place in the pool freed as by
  [discard](discard.md), so that a get waiting makes a new one: the lease held the only reference to it, and what
  the resource reaches may die in the same sweep. A pool that dies in the same sweep is left alone
  ([the rules of core](../../core/README.md#the-rules), rule 5).

## How it works

A lease is made by its get where the get's result lies, the resource moved into it from the idle list. Its end gives
the resource back in the thread that ends it, under the pool's lock, taken with one compare-exchange when it is free.
When nobody waits, the pool is open, the resource is within its times and the idle list has room, the end is one hold
of the lock and one move of `T`, into the list, where the resource is constructed in place: a move that throws leaves
the list and the counts as they were, and the lease gives its permit back. Anything else is done in the same hold: the
resource is moved out of the lease and handed, with its permit, to the first get waiting, or dropped, its permit given
back. A full idle list below `max_idle` is grown first: the hold lets go, the larger list is made, and the lock is
taken again. Nothing is allocated under the lock, and what is dropped is destroyed after it.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](pool-lease.md) | takes another lease's resource over |
| `(destructor)` | gives the resource back to the pool, or drops it |
| [operator=](operator_assign.md) | gives this lease's resource back, then takes another's over |

#### Observers

| Function | Description |
|---|---|
| [operator*, operator-\>](operator_deref.md) | the resource |
| [operator bool](operator_bool.md) | checks whether the lease holds a resource |
| [made](made.md) | when the resource was made |

#### Modifiers

| Function | Description |
|---|---|
| [discard](discard.md) | drops a broken resource instead of giving it back |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::pool<string> p([] { return string("conn"); });
    {
        auto l = p.get().wait();
        println("{} {}", **l, (*l)->size());
    }
    println("{} idle", p.idle());
}
```

Output:

```text
conn 4
1 idle
```

## See also

- [pool](../pool/README.md): where it comes from
- [get](../pool/get.md): what gives it
