[sgcl](../README.md) › [sim](README.md)

# sgcl::sim::run

```cpp
namespace sgcl::sim {
    template<class F>
    expected<summary, failure> run(uint64_t seed, F test, const options& o = {});
}
```

Runs the test under the seed, on the calling thread, and returns the [summary](summary.md) of a run that passed or
its [failure](failure/README.md). `test` is a function of a [world](world/README.md) returning `async::task<>`, or
`async::task<expected<void, E>>`, whose error fails the run as a check does (the error's `message()`, `what()` or
text is the signature). Called from a thread that is not a worker (the test's own); a run inside a run fails with
`failure_kind::escape`.

The same seed and options give the same run: the same steps, the same faults, the same
[trace hash](summary.md). A failed seed is run once more with its [trace](trace.md) written (`trace_level::failure`,
the default), and the failure's message names the seed: a run is replayed by calling it again with that seed
(`SGCL_SIM_TRACE=full` writes its whole trace, `SGCL_SIM_ALLOW=id,id` lets only those faults fire; `SGCL_SIM_SEED`
is [explore](explore.md)'s).

## How it works

The call stops the runtime (`scheduler::stop`: the workers, the timers' thread, the reactor's and the blocking pool
joined), installs the run's clock, network and the main machine's disk, and starts the test's task on the main
machine. From then on the calling thread runs every step: a task resumed to its next suspension, or a job of the
blocking pool, the next one drawn from the seed; when nothing is ready the clock jumps to the earliest timer. The run
ends with the test's task, a failure or a limit; everything else is abandoned, the hooks are taken off, the devices
uninstalled and the clock given back. The next task the program starts starts the runtime again.

No thread but the calling one touches the run. While the run goes on, a thread of the program that wakes a task (the
run's or not), arms a timer, submits a blocking job, registers signals or makes a call that escapes, and a destructor
the collector runs that wakes a task of the run, submits a blocking job, registers signals or makes a call that
escapes, records it in one atomic word of the run, the first report winning
([What leaves the world](README.md#what-leaves-the-world)). What either hands over is dropped, recorded or not: a
timer a destructor the collector runs arms, and a task it wakes that is not the run's, are dropped without a record.
The calling thread reads the word before each step and makes the failure there (`failure_kind::escape`), at its own
step and time; at the end it reads the word once more and closes it, so a report that came after the last step still
fails the run, and one that comes after the close is refused and fails no later run either.

From its start to its end the run holds the handler of [on_unhandled](../async/on_unhandled.md): what a task of the
run let go of threw and nobody read, found on the calling thread, fails the run (`failure_kind::unhandled`), and at
the end the handler the program had is put back. Every other report while the run goes on goes to the handler the
program had when the run began, and the run is not touched from there: one from another thread (a thread of the
program that lets go of a task, the run's or not; the collector's, for a task no run made) and one of a task of an
earlier run let go of on the calling thread. After the run, a task of the run whose object the program kept reports
where the program lets go of it, as any task does. What the collector's sweep lets go of (during the run or after it,
at a time no seed replays) reaches neither handler, whatever held the task: a frame the run abandoned, or an object of
the program the collector destroys while the task's frame lives on.

A step costs the resumption of a frame, a few hashes of the trace and the read of that word, one relaxed load and a
compare, which does not show in a measurement (a step of a run of yields took 55.6 ns before it and 56.2 ns with it, a
difference within the noise). A step allocates its trace line only while the trace is kept (`trace_level::full`, or
the run of a failed seed that writes it: the last 262,144 lines at most), and a task's first step the text of its
trace event, kept or not; nothing else but what the program allocates. Each run starts and joins one watchdog thread
(`options::step_wall_limit`).

## Parameters

| Parameter | Description |
|---|---|
| `seed` | the seed every draw of the run comes from |
| `test` | the test: a function of a `world`, returning `async::task<>` or `async::task<expected<void, E>>` |
| `o` | the run's [options](options.md) |

## Return value

The [summary](summary.md) of a run that passed, or the [failure](failure/README.md) of the first problem found.

## Complexity

The steps of the run.

## Exceptions

None of its own: what the test throws fails the run (`failure_kind::exception`).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> two_timers(sim::world w) {
    time_point t0 = clock::now();
    co_await async::sleep(1min);
    co_await async::sleep(30s);
    w.check(clock::now() - t0 == 90s, "a minute and a half");
}

int main() {
    auto r = sim::run(1, two_timers);
    println("{}, {} of virtual time", r ? "passed" : "failed", r->elapsed.to_string());
    auto again = sim::run(1, two_timers);
    println("the same trace: {}", again->trace_hash == r->trace_hash);
}
```

Output:

```text
passed, 1m30s of virtual time
the same trace: true
```

## See also

- [explore](explore.md): many seeds
- [options](options.md), [summary](summary.md), [failure](failure/README.md)
- [sgcl::sim](README.md)
