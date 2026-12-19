[sgcl](../../README.md) › [async](../README.md) › [semaphore](README.md)

# sgcl::async::semaphore::release

```cpp
void release();            // (1)
void release(size_t n);    // (2)
```

Gives a permit (1), or `n` (2), back, and grants the waiters at the head of the list whose requests now fit, in the
order they came: a thread or a task in [acquire](acquire.md), or a select with an [on_acquire](on_acquire.md) case.
Any thread or task may release, not only one that acquired: a semaphore counts permits, it does not know their
holders.

What would take the semaphore past its maximum is lost: the semaphore never holds more permits than the
[max](max.md) its constructor gave it. An `n` of zero does nothing.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the permits given back |

## Return value

None.

## Complexity

Constant when nobody waits: an atomic add and a look at the count of the waiters. Otherwise linear in the waiters it
grants: the lock, a compare-exchange each, and their wakes after the lock.

## Exceptions

`std::system_error` when the wake of a waiting task must start the scheduler's workers and a thread cannot be
started ([README: The rules](../README.md#the-rules), 5). The permits are given back all the same.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a semaphore that dies in
the same sweep, `release` does nothing and wakes no one: nothing of its state is read ([the rules of
core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::semaphore slots(1, 4);
    slots.release();
    println("{}", slots.available());
    slots.release(5);  // past the maximum: lost
    println("{}", slots.available());
}
```

Output:

```text
2
4
```

## See also

- [acquire](acquire.md), [try_acquire](try_acquire.md), [on_acquire](on_acquire.md): take permits
- [sgcl::async::semaphore](README.md)
