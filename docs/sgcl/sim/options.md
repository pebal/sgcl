[sgcl](../README.md) › [sim](README.md)

# sgcl::sim::options

```cpp
#include <sgcl/sim/options.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    struct options {
        schedule order = schedule::random;
        unsigned pct_depth = 3;
        duration time_limit = 1 * hour;
        uint64_t step_limit = 50'000'000;
        duration step_wall_limit = 10 * second;
        fault faults = fault::all;
        bool swarm = true;
        double site_activation = 0.25;
        double site_rate = 0.25;
        vector<string> allow;
        net::simulated_network::link link = {.latency = 1 * millisecond, .jitter = 1 * millisecond};
        io::simulated_disk::options disk = {.latency = 50 * microsecond,
                                            .jitter = 200 * microsecond};
        time::datetime start = time::datetime::from_unix(1767225600, time::zone::utc());
        unsigned workers = 4;
        trace_level trace = trace_level::failure;
        string trace_dir;
        bool check_determinism = false;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What a [run](run.md) is: the order of its steps, its limits, the faults that may fire, the conditions of its
network and disks, its clock and its trace. A plain struct, its fields set by name; every seed of
[explore](explore.md) takes `explore_options::run`.

## Member objects

| Member | Description |
|---|---|
| `order` | how the next task is picked ([schedule](schedule.md)); `random` by default |
| `pct_depth` | PCT's depth: `pct_depth - 1` change points; 3 by default |
| `time_limit` | the most virtual time a run may take (`failure_kind::time_limit`); an hour by default |
| `step_limit` | the most steps a run may take (`failure_kind::step_limit`: a livelock); 50 million by default |
| `step_wall_limit` | the most real time one step may take before the watchdog ends the process (`failure_kind::stuck`); 10 s by default |
| `faults` | the [fault](../core/fault.md) classes that may fire at all; every class by default |
| `swarm` | swarm testing (Groen et al.): each run turns a seeded half of the classes off, since some bugs need a quiet path that constant noise hides; on by default |
| `site_activation` | the share of buggify points live in a run, each decided once per run (FoundationDB's); 0.25 by default |
| `site_rate` | the share of a live point's hits that fire; 0.25 by default |
| `allow` | when not empty, only these fault ids fire (a failure's [faults](failure/faults.md), to replay it without noise) |
| `link` | the network's default [link](../net/simulated_network-link.md) between machines; 1 ms of latency and up to 1 ms of jitter by default |
| `disk` | every machine's [disk options](../io/simulated_disk-options.md) unless its own; 50 us of latency and up to 200 us of jitter by default (the seed mixed with the run's) |
| `start` | the wall clock at the start of every run (`time::now()`); 2026-01-01T00:00:00Z by default |
| `workers` | what `scheduler::workers()` answers during the run, for code that sizes things by it (one thread runs everything); 4 by default |
| `trace` | what of the trace is written ([trace_level](trace_level.md)); `failure` by default |
| `trace_dir` | the real directory the traces are written to; empty: `$TMPDIR`, else `/tmp` |
| `check_determinism` | every seed run twice and the trace hashes compared; off by default |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    sim::options o;
    o.order = sim::schedule::pct;
    o.faults = fault::none;
    o.time_limit = 10 * second;
    auto r = sim::run(1, [](sim::world) -> async::task<> {
        co_await async::sleep(1min);
    }, o);
    bool late = !r && r.error().kind() == sim::failure_kind::time_limit;
    println("{}", late ? "over the time limit" : "within it");
}
```

Output:

```text
over the time limit
```

## See also

- [run](run.md), [explore](explore.md)
- [sgcl::sim](README.md)
