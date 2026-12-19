[sgcl](../../README.md) › [sim](../README.md) › [failure](README.md)

# sgcl::sim::failure::message

```cpp
string message() const;
```

Returns one line: the scenario, the seed, the [kind](kind.md) and the [signature](signature.md), the
step and the time, the [faults](faults.md) (their number and the first 16, then how many more: all of them in
[faults](faults.md)), the [trace](trace_path.md), and how to replay the seed: a [run](../run.md)'s by the same call
(`sim::run(<seed>, ...) again in <program>`), an [explore](../explore.md)'s by `SGCL_SIM_SEED=<seed> <program>`; both
preceded by `SGCL_HASH_SEED=<key>` when the seed ran under a known hash key (the environment's, or the one explore
gives its worker processes).

## Parameters

None.

## Return value

The line.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the failure is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    auto r = sim::run(37, [](sim::world w) -> async::task<> {
        co_await async::sleep(14ms);
        w.check(false, "the value was loaded 2 times");
    });
    println("{}", r.error().message());
}
```

Sample output:

```text
sim: "" failed at seed 37 (check: the value was loaded 2 times) at step 2, 0.014000s, 0 faults; trace /tmp/sgcl-sim-run-37.jsonl; replay: sim::run(37, ...) again in ./a.out
```

## See also

- [sgcl::sim::failure](README.md)
