[sgcl](../../README.md) › [async](../README.md) › [semaphore](README.md)

# sgcl::async::semaphore::on_acquire

```cpp
template<class F>
auto on_acquire(F f) noexcept(std::is_nothrow_move_constructible_v<F>);              // (1)
template<class F>
auto on_acquire(size_t n, F f) noexcept(std::is_nothrow_move_constructible_v<F>);    // (2)
```

Makes a case of a [select](../select.md) that takes a permit (1), or `n` together (2): when the select takes the case,
the permits are the body's and `f()` is called. A select may so wait for permits beside a channel, a timer or a stop.

The case is made with the permits taken when they are free and nobody waits, and otherwise with a place on the list
of the waiters, which a release grants. When the select takes another case, or is never carried out, the case gives
its permits back, or its place up, when it is destroyed: a case that is not served takes nothing. The permits stay
taken when `f` returns: the program gives them back with [release](release.md). An `n` past the maximum makes a case
that is never served. The case keeps the semaphore's address: the semaphore outlives it, to its destruction.

## How it works

The case is made at once, before the select is carried out. When the permits are free and nobody waits, they are
taken then with a compare-exchange and the case holds them: nothing is allocated, and the select serves the case at
once. Otherwise the case takes its place on the list of the waiters, one managed object of six words, and a select
that waits on it is woken by the release that grants the permits, on the releasing thread: the grant claims the
select and hands its task to the scheduler or wakes its thread. A case past the maximum allocates nothing and is
never served. A case dropped unserved gives back what it was granted, or is marked cancelled under the list's lock:
it leaves the list when it reaches its head, and once the cancelled waiters are sixteen or more and outnumber the live
ones the list is compacted, the live ones kept in their order. The list so holds at most twice its live waiters and
fifteen more, however many selects are lost behind a request that does not fit, and the compaction costs a constant
amortised over the cancels. What the select allocates for a wait of its own (its shared state and a waiter per case) is the select's.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the permits to take together |
| `f` | the body of the case, called with no arguments once the permits are taken |

## Return value

A case of a [select](../select.md), of a type of the library. The select waits until one of its cases can be
served; when it takes this one, `f()` runs with the permits taken. With [otherwise](../otherwise.md) beside it, a
semaphore without enough free permits is not waited for.

## Complexity

Constant: a compare-exchange, or a place on the list in at most one managed object of six words.

## Exceptions

What the move constructor of `F` throws; none when it is noexcept. When the case is served, what `f` throws comes
out of the select, and the permits are taken.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a semaphore that dies in
the same sweep, the case is never served, as one for more permits than the max: nothing of its state is read ([the
rules of core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::semaphore memory(10);
    for (size_t n : {4, 4, 4}) {
        async::select(
            memory.on_acquire(n, [n] { println("{} taken", n); }),
            async::otherwise([] { println("not enough free"); })
        ).wait();
    }
    println("{}", memory.available());
}
```

Output:

```text
4 taken
4 taken
not enough free
2
```

## See also

- [select](../select.md): the cases and how one is chosen
- [acquire](acquire.md): the permits outside a select
- [release](release.md): gives the permits back
- [sgcl::async::semaphore](README.md)
