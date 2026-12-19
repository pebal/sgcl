[sgcl](../../README.md) › [async](../README.md) › [manual_clock](README.md)

# sgcl::async::manual_clock::run

```cpp
template<class T>
T run(task<T> t);      // (1)
void run(task<> t);    // (2)
```

Runs `t` to its end on the calling thread, moving the manual time for it: whenever every task waits (no task ready,
none running, every worker asleep) and the [blocking pool](../blocking_pool/README.md) has no job, the time jumps to
the earliest timer armed, which fires, as [advance_to](advance_to.md) of its point would fire it. A task that sleeps a
minute, retries every ten seconds or waits for a timeout of thirty takes a few jumps, microseconds of wall time, and no
test has to know how far to advance: what Go's `testing/synctest` and tokio's paused clock, which advances by itself,
do.

Before `t` starts, the tasks started already reach their waits: a server spawned before the call is listening when the
client in `t` connects. The call returns when `t` has ended, with its value (1), or rethrows what `t` threw; the tasks
`t` started and left running stay as they are, and the time stays where it was moved to.

With no timer armed and no job in the pool, what may still end `t` is outside the workers (a real socket, another
thread): the call waits for it in real time, as `t.wait()` would. A task that waits for something that never comes
waits forever here too; one that ticks forever while `t` waits for nothing moves the time forever.

The clock must be installed (asserted in debug builds), and the call is made from a thread that is not a worker, as
[advance](advance.md) is: a build with assertions says so at a call from a worker (`run(t) blocks the worker:
co_await t from a task`).

## Parameters

| Parameter | Description |
|---|---|
| `t` | the task: started by the call when it was not yet, or one started before (a spawned one) |

## Return value

- (1) The value of `t`.
- (2) None.

## Complexity

The timers that fire before `t` ends, each moved to once, and the waits for the workers to settle between them.

## Exceptions

What `t` throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

// Three tries twenty seconds apart, the third one answered
async::task<int> fetch_with_retries(async::channel<int> answers) {
    for (int attempt : range(1, 4)) {
        int got = 0;
        co_await async::select(answers.on_receive([&](int v) { got = v; }),
                               async::timeout(20s, [] {}));
        if (got) {
            co_return attempt;
        }
    }
    co_return 0;
}

async::task<> answer_late(async::channel<int> answers) {
    co_await async::sleep(50s);
    co_await answers.send(42);
}

int main() {
    async::manual_clock clock;
    clock.install();
    async::channel<int> answers;
    auto late = async::spawn(answer_late(answers));
    time_point start = clock.now();
    auto wall = std::chrono::steady_clock::now();
    int attempt = clock.run(fetch_with_retries(answers));
    println("answered on try {} after {}", attempt, duration(clock.now() - start).to_string());
    println("{}", std::chrono::steady_clock::now() - wall < 1s);
}
```

Output:

```text
answered on try 3 after 50s
true
```

## See also

- [advance](advance.md), [advance_to](advance_to.md): the time moved by the test
- [net::simulated_network](../../net/simulated_network/README.md): a network whose delays are timers of this clock
- [sgcl::async::manual_clock](README.md)
