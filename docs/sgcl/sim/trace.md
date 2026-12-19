[sgcl](../README.md) › [sim](README.md)

# sgcl::sim: the trace of a run

```cpp
#include <sgcl/sim/options.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    enum class trace_level : uint8_t { off, failure, full };
}
```

Every run computes a hash of what happened in it, and may write it out as a trace, a file of JSON Lines: one header
line, then one event per line. The hash is [summary](summary.md)`::trace_hash`; two runs of the same seed and
options have the same one, which is how a run's determinism is checked. The file is written to
`options::trace_dir` (`$TMPDIR` or `/tmp` when empty) as `sgcl-sim-<scenario>-<seed>.jsonl`, after the run, when the
hooks are off, so it lands on the real disk; [failure::trace_path](failure/trace_path.md) names it.

```text
{"sgcl_sim":1,"seed":37,"scenario":"cache loads once","schedule":"random","faults":"0x0000ffff","dropped":0}
{"s":0,"t":"0.000000","ev":"run","seed":37,"scenario":"cache loads once"}
{"s":0,"t":"0.000000","ev":"task","task":1,"parent":0,"m":"main"}
{"s":1,"t":"0.000000","ev":"step","task":1}
{"s":12,"t":"0.010000","ev":"fault","id":"delayed_wake@src/sim/world.cpp:327#4","task":3}
{"s":40,"t":"1.200000","ev":"disk","op":"write","path":"/data/wal","r":0}
{"s":41,"t":"1.250000","ev":"crash","m":"db","kind":"power"}
{"s":41,"t":"0.014000","ev":"fail","kind":"check","what":"the value was loaded 2 times"}
```

## Rules

- The events: a run's start, a task's birth with its parent and machine, every step with its task and the time, every
  fault with its id, every operation of a disk with its result, a crash, a restart, a check that failed, a property
  reached ([world::sometimes](world/sometimes.md)), the failure. A jump of the clock that wakes nothing is not an
  event, and nothing about memory is: the collector's timing changes neither the hash nor the text.
- A fault's id is `<class>@<file>:<line>#<hit>`: its class, its point's place in the source (from the library's or
  the tests' top directory), and how many times the point had been reached before in the run. It is what
  [options](options.md)`::allow` and the shrinking work on.
- The text keeps the last 262,144 events; the header says how many were dropped before them.
- A trace replays only with the same program: the same build, the same seed, the same options.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    auto r = sim::run(3, [](sim::world w) -> async::task<> {
        co_await async::sleep(5ms);
        w.check(false, "traced");
    });
    string path = r.error().trace_path();
    auto f = std::fopen(path.c_str(), "r");
    char line[200];
    std::fgets(line, sizeof line, f);
    std::fclose(f);
    std::remove(path.c_str());
    println("{}", string(line).substr(0, 25));
}
```

Output:

```text
{"sgcl_sim":1,"seed":3,"s
```

## See also

- [trace_level](trace_level.md), [options](options.md)
- [sgcl::sim](README.md)
