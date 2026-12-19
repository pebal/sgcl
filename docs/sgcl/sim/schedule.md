[sgcl](../README.md) › [sim](README.md)

# sgcl::sim::schedule

```cpp
#include <sgcl/sim/options.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    enum class schedule : uint8_t { random, pct, fifo };
}
```

How a run picks the next task among the ready ones, at every step (`options::order`). `random` finds most
ordering bugs within a few hundred seeds; PCT (probabilistic concurrency testing, Burckhardt et al. 2010) gives
every bug of a small depth a probability bound per run that a uniform choice reaches only rarely; `fifo` is a
baseline close to one worker, which explores nothing.

| Value | Description |
|---|---|
| `random` | a uniform draw among the ready tasks (the default) |
| `pct` | each task a priority drawn from the seed, the highest runs; at `pct_depth - 1` steps drawn from the seed the running task drops to the lowest, and a task that yields drops too |
| `fifo` | in the order the tasks became ready |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> three(sim::world w) {
    tracked_ptr order = make_tracked<std::string>();
    async::wait_group wg;
    for (char c : {'a', 'b', 'c'}) {
        wg.add(1);
        async::go([order, wg, c]() -> async::task<> {
            *order += c;
            wg.done();
            co_return;
        });
    }
    co_await wg;
    w.check(*order == "abc", "started in order, ran " + string(*order));
}

int main() {
    auto r = sim::run(1, three, {.order = sim::schedule::fifo});
    println("fifo: {}", r ? "abc" : r.error().signature());
}
```

Output:

```text
fifo: abc
```

## See also

- [options](options.md)
- [sgcl::sim](README.md)
