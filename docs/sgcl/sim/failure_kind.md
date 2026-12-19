[sgcl](../README.md) › [sim](README.md)

# sgcl::sim::failure_kind

```cpp
#include <sgcl/sim/options.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    enum class failure_kind : uint8_t {
        check, exception, unhandled, deadlock, time_limit, step_limit,
        escape, blocking_wait, nondeterminism, stuck
    };
}
```

Why a run failed ([failure::kind](failure/kind.md)). The first problem found ends the run after its step;
`blocking_wait` and `stuck` end the process (no step returns from them), the seed printed on stderr.

| Value | Description |
|---|---|
| `check` | [world::check](world/check.md) was false, or the test returned an error |
| `exception` | the test's task threw |
| `unhandled` | a task let go of threw (`async::on_unhandled`, Go's panic) |
| `deadlock` | nothing ready, no timer armed, the test not done |
| `time_limit` | the virtual time passed `options::time_limit` |
| `step_limit` | more steps than `options::step_limit`: a livelock |
| `escape` | the program left the simulated world (a thread outside the run, a real descriptor, a child process) |
| `blocking_wait` | a thread's blocking form on the run's own thread |
| `nondeterminism` | the same seed gave another trace hash |
| `stuck` | a step did not return in real time (`options::step_wall_limit`) |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    auto r = sim::run(1, [](sim::world) -> async::task<> {
        async::channel<int> never(1);
        co_await never.receive();
    }, {.trace = sim::trace_level::off});
    println("{}", r.error().kind() == sim::failure_kind::deadlock);
}
```

Output:

```text
true
```

## See also

- [failure](failure/README.md)
- [sgcl::sim](README.md)
