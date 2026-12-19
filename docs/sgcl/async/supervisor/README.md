[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::supervisor

```cpp
#include <sgcl/async/supervisor.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class supervisor {
    public:
        friend bool operator==(const supervisor& a, const supervisor& b) noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::supervisor` keeps tasks up, Erlang/OTP's supervisor: children [added](add.md) as factories of tasks are
started in order by [run](run.md) and started again when they end, by a [strategy](../restart_strategy.md), until the
restarts come too often. A long-lived consumer, a subscription to MQTT, AMQP or NATS, a WebSocket client, a watcher of
files, a cron, is a child that gets up after a failure instead of dying quietly. A supervisor's run is a task, and so
a child of another supervisor: supervisors make a tree, and a subtree that gives up is a failed child of its parent,
which applies its own strategy. C++, Go and Rust's standard libraries have nothing of the kind; Akka has it for
actors.

A child is told to stop only through its [stop_token](../stop_token/README.md): a task cannot be stopped from outside
([README: The rules](../README.md#the-rules), 3). So a restart of several children, `one_for_all` or `rest_for_one`,
requests the stop of the ones still running, waits for their ends, then starts them again in order. Each child's end,
an exception or an `expected` holding an error being a failure, is told to `on_exit` of the
[options](../supervisor_options.md), and without one a failure is a line on stderr, as an exception of a task nobody
waits for is. The restarts of the last `within` are counted: one past `max_restarts` stops every child and ends the
run with [supervisor_error](../supervisor_error/README.md). The n-th restart of the period first waits the n-th delay
of the options' [retry_policy](../retry_policy.md), so a child that fails at once does not spin.

## Rules

- A supervisor is a handle: one word, a tracked word to its children, which copies share, and the supervisor moved
  from too (a move copies the word); none is empty; a child factory of a parent captures it by value ([README: Handles](../README.md#handles)).
- Children are added before the run; one added while it runs is a `logic_error`. A second run at once is a
  `logic_error` too; a run after the first ended starts the children afresh, as the parent's restart of a subtree
  does.
- A child is a coroutine function taking its `stop_token` (or nothing), giving `task<>` or `task<expected<void, E>>`.
  It leaves when its token is stopped; a child that ignores its token holds up the restart of its group and the end
  of the run.
- The slog line of a failure is the program's: async lies under slog, so `on_exit` is where a
  [slog::logger](../../slog/logger/README.md) writes it.
- Nothing of a tree is a root: the children's tasks hold the run by tracked words, and a tree nobody waits for is
  collected once it ends.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](supervisor.md) | makes a supervisor with its options |
| [operator==](operator_cmp.md) | checks whether two supervisors are the same |

#### Operations

| Function | Description |
|---|---|
| [add](add.md) | adds a child: a name, a factory of its task, when it is started again |
| [run](run.md) | starts the children and keeps them up until a stop or too many restarts |

#### Observers

| Function | Description |
|---|---|
| [children](children.md) | the children added |

## Complexity

A start of a child: its factory's task and a small task that awaits it and reports its end on a channel. A restart:
the stop of the group's tokens, the receipt of their ends, the wait of the policy, the starts.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// A consumer whose connection drops twice before it stays up until the stop
async::task<> consume(async::stop_token stop, atomic<int>& connects, async::event up) {
    if (++connects <= 2) {
        throw runtime_error("connection reset");
    }
    up.set();
    co_await stop.stopped();
}

int main() {
    atomic<int> connects = 0;
    async::event up;
    async::supervisor root({.name = "feeds", .on_exit = [](const async::child_exit& e) {
        println("{}: {}", e.child, e.failed ? e.error : string("ended"));
    }});
    root.add("mqtt", [&connects, up](async::stop_token t) { return consume(t, connects, up); });
    async::stop_source quit;
    async::task run = async::spawn(root.run(quit.token()));
    up.wait();
    quit.request_stop();
    println("stopped cleanly: {}", run.wait().has_value());
}
```

Output:

```text
mqtt: connection reset
mqtt: connection reset
mqtt: ended
stopped cleanly: true
```

## See also

- [supervisor_options](../supervisor_options.md): the strategy, the limits, the spacing and the report
- [restart_strategy](../restart_strategy.md), [child_restart](../child_restart.md): what is started again
- [task_group](../task_group/README.md): children waited for as one, failing as one
- [retry](../retry.md): one call tried again
