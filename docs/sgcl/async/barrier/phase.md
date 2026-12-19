[sgcl](../../README.md) › [async](../README.md) › [barrier](README.md)

# sgcl::async::barrier::phase

```cpp
uint64_t phase() const noexcept;
```

The phases ended so far: 0 for a new barrier, one more each time the last participant of a phase arrives (or drops).

## Parameters

None.

## Return value

The number of phases ended.

## Complexity

Constant: one atomic load.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::barrier b(1);
    println("{}", b.phase());
    for (int i : range(5)) {
        b.arrive_and_wait().wait();
    }
    println("{}", b.phase());
}
```

Output:

```text
0
5
```

## See also

- [expected](expected.md): the participants of the current phase
- [sgcl::async::barrier](README.md)
