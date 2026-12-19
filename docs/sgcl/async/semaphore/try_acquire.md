[sgcl](../../README.md) › [async](../README.md) › [semaphore](README.md)

# sgcl::async::semaphore::try_acquire

```cpp
bool try_acquire() noexcept;            // (1)
bool try_acquire(size_t n) noexcept;    // (2)
```

Takes a permit (1), or `n` together (2), when they are free and nobody waits before, and returns at once either way:
all of them or none. A task may call it, since it never waits.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the permits to take together |

## Return value

`true` when the permits were taken; `false` when not enough were free, somebody waited for permits already, or `n`
is past the maximum.

## Complexity

Constant: a look at the waiters and a compare-exchange.

## Exceptions

None.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a semaphore that dies in
the same sweep, `try_acquire` gives `false`: nothing of its state is read ([the rules of
core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::semaphore slots(5);
    println("{}", slots.try_acquire());
    println("{}", slots.try_acquire(3));
    println("{}", slots.try_acquire(2));  // one free: none taken
    slots.release(1);
    println("{} {}", slots.try_acquire(2), slots.available());
}
```

Output:

```text
true
true
false
true 0
```

## See also

- [acquire](acquire.md): the permits that wait
- [available](available.md): the permits free now
- [sgcl::async::semaphore](README.md)
