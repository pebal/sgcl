[sgcl](../../README.md) › [sim](../README.md) › [failure](README.md)

# sgcl::sim::failure::failure

```cpp
failure() noexcept;
```

Makes an empty failure: a handle that holds no failed run, for a field or a local that a run's error is given to
later. Every operation of an empty failure, [message](message.md) and the observers, throws `std::logic_error` at
the call. A failure a run or an exploration returns is never empty. The copy and the move are implicit: a copy is the
same failure, and so is the failure moved from (a move copies the word).

## Parameters

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;

int main() {
    sim::failure kept;
    try {
        kept.seed();
    } catch (const logic_error& e) {
        println("{}", e.what());
    }
    auto r = sim::run(3, [](sim::world) -> async::task<> {
        throw std::out_of_range("index 9");
        co_return;
    }, {.trace = sim::trace_level::off});
    kept = r.error();
    sim::failure moved = std::move(kept);
    println("{} {}", kept.seed(), &kept.signature() == &moved.signature());
}
```

Output:

```text
sgcl::sim::failure: an operation on an empty handle (default-constructed)
3 true
```

## See also

- [run](../run.md), [explore](../explore.md)
- [sgcl::sim::failure](README.md)
