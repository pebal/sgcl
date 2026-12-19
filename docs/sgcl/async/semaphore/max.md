[sgcl](../../README.md) › [async](../README.md) › [semaphore](README.md)

# sgcl::async::semaphore::max

```cpp
size_t max() const noexcept;
```

The most permits the semaphore holds: the `max` of its [constructor](semaphore.md), or the permits it was made with
when that was zero, or one for `semaphore(0)`. A release never takes the semaphore past it, and an
[acquire](acquire.md) of more gives `false` at once.

## Parameters

None.

## Return value

The maximum, fixed for the life of the semaphore.

## Complexity

Constant.

## Exceptions

None.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a semaphore that dies in
the same sweep, `max()` gives 0: nothing of its state is read ([the rules of core](../../core/README.md#the-rules),
rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::semaphore a(4);
    async::semaphore b(1, 8);
    async::semaphore c(0);
    println("{} {} {}", a.max(), b.max(), c.max());
}
```

Output:

```text
4 8 1
```

## See also

- [available](available.md): the permits free now
- [sgcl::async::semaphore](README.md)
