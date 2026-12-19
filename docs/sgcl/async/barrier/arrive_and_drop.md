[sgcl](../../README.md) › [async](../README.md) › [barrier](README.md)

# sgcl::async::barrier::arrive_and_drop

```cpp
void arrive_and_drop();
```

Leaves the barrier: the current phase and every later one expect one participant fewer, and when the others of this
phase have arrived already, the phase ends here (the completion runs on this call). It never waits: the participant
that drops goes on at once, and never arrives again.

## Parameters

None.

## Return value

None.

## Complexity

Constant: a compare-exchange; when it ends the phase, what the last arrival does.

## Exceptions

When it ends the phase: what the completion throws, after the others are let go, and `std::system_error` when the
close's wake starts the scheduler's workers and one cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<int> worker(async::barrier step, int rounds) {
    for (int r : range(rounds)) {
        co_await step.arrive_and_wait();
    }
    step.arrive_and_drop();  // done: the others no longer wait for this one
    co_return rounds;
}

int main() {
    async::barrier step(3);
    vector<async::task<int>> workers;
    for (int rounds : {1, 2, 4}) {
        workers.push_back(async::spawn(worker(step, rounds)));
    }
    int total = 0;
    for (auto& w : workers) {
        total += w.wait();
    }
    println("{} rounds, {} expected now", total, step.expected());
}
```

Output:

```text
7 rounds, 0 expected now
```

## See also

- [arrive_and_wait](arrive_and_wait.md): an arrival that waits
- [expected](expected.md): the participants a phase waits for
- [sgcl::async::barrier](README.md)
