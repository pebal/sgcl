[sgcl](../../README.md) › [sim](../README.md) › [world](README.md)

# sgcl::sim::world::random

```cpp
math::random random() const;
```

Returns a generator of the test's own stream of the seed, for the test's choices (when to crash, where
to cut): another one at each call, the program's draws never moving it, so that a change of the program does not
change the test's choices for a seed.

## Parameters

None.

## Return value

A [math::random](../../math/random/README.md) keyed by the seed and the call's number.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    tracked_ptr first = make_tracked<int64_t>(0);
    for (int i : range(2)) {
        sim::run(9, [first, i](sim::world w) -> async::task<> {
            auto rnd = w.random();
            int64_t v = rnd.next_int(1000);
            if (i == 0) {
                *first = v;
            } else {
                println("the same draw: {}", v == *first);
            }
            co_return;
        });
    }
}
```

Output:

```text
the same draw: true
```

## See also

- [sgcl::sim::world](README.md)
