[sgcl](../README.md) › [sim](README.md)

# sgcl::sim::explore

```cpp
namespace sgcl::sim {
    template<class F>
    expected<explore_summary, failure> explore(F test,                            // (1)
                                               const explore_options& o = {});
    expected<explore_summary, failure> explore(const scenario& s,                 // (2)
                                               const explore_options& o = {});
}
```

Runs the test under the seeds `first_seed`, `first_seed + 1`, ... until one fails or `seeds` have passed, and
returns the [explore_summary](explore_summary.md) of what passed or the [failure](failure/README.md) of the first seed
that failed: checked against a replay of the seed, its faults cut down to the ones it needs, and run once more with
its trace written.

1. In this process, one seed after another; `test` as [run](run.md)'s.
2. A registered [scenario](scenario/README.md): in this process when `workers` is 1, else in `workers` processes,
   the program run again with `SGCL_SIM_WORKER` in its environment (its `main` must call [init](init.md) first).

The environment overrides the options, so a failure printed by CI is replayed without a rebuild: `SGCL_SIM_SEED=n`
runs that seed alone with its trace written, `SGCL_SIM_ALLOW=id,id` lets only those faults fire,
`SGCL_SIM_TRACE=full` writes every seed's trace.

## How it works

Every fourth seed runs with `schedule::pct` at a depth of 2 to 4 (`mix_schedules`). The first seed and every
hundredth (every seed with `check_determinism`) run twice in the process that runs them, this one or a worker, and
their trace hashes are compared (`failure_kind::nondeterminism` when they differ). A failure
is shrunk by ddmin (Zeller and Hildebrandt) over the fault ids that fired: the seed run again with `allow` set to a
subset, a subset kept when it fails with the same kind and signature, within `shrink_runs` runs. Because every draw
is keyed by its site and its hit, the faults kept keep their identity.

With processes, each worker takes the next seed when it is done with one, so the load balances itself; a seed's
result is one line on the worker's standard output. On the first failure no seed is handed out any more, the seeds
in progress finish (so the failure reported is the lowest failing seed, as in one process), and the replay and the
shrinking run in fresh processes: a scenario that depends on what earlier seeds left in the process fails the replay.
A worker that dies mid-seed (a signal, the watchdog) is that seed's failure (`failure_kind::stuck`). A worker reads
its options and every seed's line whole, at any length (an `allow` list of any size, a replay's faults). The thread
that explores waits for its workers (a line written into a worker's full pipe, the answers of the busy workers, a
replay's answer) as io's waits do: the collector reads its stack only down to the stack pointer it published as the
wait began, so what its earlier, deeper calls left lower on its stack keeps nothing alive meanwhile
([the rules of core](../core/README.md#the-rules), rule 1). A worker waits the same way for its parent, for its next
line and for the write of its answer, so what a seed's run left on its stack keeps nothing alive between seeds.

## Parameters

| Parameter | Description |
|---|---|
| `test` | (1) the test: a function of a `world`, returning `async::task<>` or `async::task<expected<void, E>>` |
| `s` | (2) a registered scenario |
| `o` | the seeds, the processes and every seed's options ([explore_options](explore_options.md)) |

## Return value

The [explore_summary](explore_summary.md) when every seed passed, or the [failure](failure/README.md) of the first that failed.

## Complexity

The steps of every seed run, the shrinking's runs besides.

## Exceptions

None of its own.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

// a cache that loads on a miss: two tasks that miss at once both load
struct cache {
    tracked_ptr<map<string, int>> values = make_tracked<map<string, int>>();
    tracked_ptr<int> loads = make_tracked<int>(0);

    async::task<int> get(string key) {
        if (auto it = values->find(key); it != values->end()) {
            co_return it->second;
        }
        co_await async::sleep(10ms);
        ++*loads;
        (*values)[key] = 42;
        co_return 42;
    }
};

async::task<> loads_once(sim::world w) {
    cache c;
    async::wait_group wg;
    auto rnd = w.random();
    for (int i : range(4)) {
        wg.add(1);
        async::go([&c, wg, delay = rnd.next_int(0, 100)]() -> async::task<> {
            co_await async::sleep(duration(std::chrono::milliseconds(delay)));
            co_await c.get("k");
            wg.done();
        });
    }
    co_await wg;
    w.check(*c.loads == 1, "loaded " + to_string(*c.loads) + " times");
}

int main() {
    auto r = sim::explore(loads_once, {.seeds = 1000, .run = {.trace = sim::trace_level::off}});
    println("{}", r ? "no failure" : "found: " + r.error().signature());
    auto again = sim::run(r.error().seed(), loads_once, {.trace = sim::trace_level::off});
    println("replayed: {}", !again && again.error().signature() == r.error().signature());
}
```

Output:

```text
found: loaded 2 times
replayed: true
```

## See also

- [run](run.md): one seed
- [scenario](scenario/README.md), [init](init.md): seeds in processes
- [explore_options](explore_options.md), [explore_summary](explore_summary.md)
- [sgcl::sim](README.md)
