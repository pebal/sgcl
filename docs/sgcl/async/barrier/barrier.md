[sgcl](../../README.md) › [async](../README.md) › [barrier](README.md)

# sgcl::async::barrier::barrier

```cpp
explicit barrier(size_t n, function<void()> completion = {});    // (1)
barrier(const barrier& other) noexcept;                          // (2)
barrier(barrier&& other) noexcept;                               // (3)
```

1. A barrier of `n` participants, at its phase 0. `completion`, if given, is called by the last participant to arrive
   in every phase, before anyone goes on.
- (2–3) The same barrier as `other`: a copy of its word. A move copies the word too, and `other` stays the same
  barrier.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the participants of a phase, from 1 to 2097151 |
| `completion` | what the last arrival of a phase runs; empty for nothing |
| `other` | the barrier shared |

## Complexity

- (1) Constant: the state and the first phase's round of waits.
- (2–3) Constant.

## Exceptions

- (1) `invalid_argument` when `n` is 0 or more than 2097151.
- (2–3) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    int phases = 0;
    async::barrier alone(1, [&] { ++phases; });
    alone.arrive_and_wait().wait();
    alone.arrive_and_wait().wait();
    async::barrier same = alone;
    println("{} {} {}", phases, same.phase(), same == alone);
    try {
        async::barrier none(0);
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
2 2 true
sgcl::async::barrier: 1 to 2097151 participants
```

## See also

- [arrive_and_wait](arrive_and_wait.md): an arrival
- [sgcl::async::barrier](README.md)
