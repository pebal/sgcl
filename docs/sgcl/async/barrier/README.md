[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::barrier

```cpp
#include <sgcl/async/barrier.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class barrier {
    public:
        class wait_op;

        friend bool operator==(const barrier& a, const barrier& b) noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::barrier` is `std::barrier` for tasks and threads, tokio's `Barrier`: *n* participants
[arrive and wait](arrive_and_wait.md) for each other; the last to arrive runs the completion, if the barrier has one,
and lets them all go, and the barrier is ready for the next phase at once. It is what a computation in phases on the
workers needs (every part of a step done before the next step reads it) and what a test of a race needs (every
participant at the line before any goes). A task that waits holds no thread; a thread waits with `.wait()`; tasks and
threads may be participants of one barrier together.

One 64-bit word holds the arrivals of the phase, the participants it expects and those the next one expects, so an
arrival, the reset by the last one and a [drop](arrive_and_drop.md) are a compare-exchange each. A phase has a
round of waits, a stack of small nodes: a participant takes it before it arrives, and the last arrival puts the next
phase's round in and closes this one, which wakes everyone, the tasks handed to the scheduler together. Nobody of the
next phase can arrive before the close, since every participant of this one waits for it, so no arrival takes a
round of the wrong phase.

## Rules

- A barrier is a handle: one word, a tracked word to its state, which copies share; [operator==](operator_cmp.md) says
  whether two are the same barrier. Tasks take it by value ([README: Handles](../README.md#handles)).
- Each participant arrives once per phase. One that arrives twice in a phase counts as two.
- The completion runs on the last participant to arrive, a thread or a task's worker, before anyone goes on; what it
  throws comes out of that participant's call, after the phase is released.
- `wait()` is a thread's: a task writes `co_await b.arrive_and_wait()` ([README: The rules](../README.md#the-rules),
  1).

## Member types

| Type | Definition |
|---|---|
| `wait_op` | the awaiter of an arrival in a task ([arrive_and_wait](arrive_and_wait.md)) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](barrier.md) | makes a barrier of n participants, with a completion or none |
| [operator==](operator_cmp.md) | checks whether two barriers are the same |

#### Operations

| Function | Description |
|---|---|
| [arrive_and_wait](arrive_and_wait.md) | arrives and waits for the others |
| [arrive_and_drop](arrive_and_drop.md) | leaves the barrier: one fewer from this phase on |

#### Observers

| Function | Description |
|---|---|
| [phase](phase.md) | the phases ended so far |
| [expected](expected.md) | the participants the current phase waits for |

## Complexity

An arrival: a compare-exchange; a wait, a node of 32 bytes on the phase's round. The last arrival: the completion, one
managed object (the next phase's round) and the close, which wakes every participant.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct grid {
    array<int, 4> cells = {1, 2, 3, 4};
    array<int, 4> next = {};
};

// Each cell becomes the sum of itself and its right neighbour, three steps
async::task<> cell(async::barrier step, tracked_ptr<grid> g, int i) {
    for (int round : range(3)) {
        g->next[i] = g->cells[i] + g->cells[(i + 1) % 4];
        co_await step.arrive_and_wait();  // every next[] written
        g->cells[i] = g->next[i];
        co_await step.arrive_and_wait();  // every cell copied before the next step reads
    }
}

int main() {
    tracked_ptr g = make_tracked<grid>();
    async::barrier step(4);
    vector<async::task<>> cells;
    for (int i : range(4)) {
        cells.push_back(async::spawn(cell(step, g, i)));
    }
    for (auto& c : cells) {
        c.wait();
    }
    println("{} {} {} {}", g->cells[0], g->cells[1], g->cells[2], g->cells[3]);
    println("{} phases", step.phase());
}
```

Output:

```text
20 24 20 16
6 phases
```

## See also

- [wait_group](../wait_group/README.md): a count down to zero, once
- [task_group](../task_group/README.md): tasks waited for as one
- [semaphore](../semaphore/README.md): a limit of holders
