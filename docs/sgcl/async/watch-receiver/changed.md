[sgcl](../../README.md) › [async](../README.md) › [watch](../watch/README.md) › [receiver](README.md)

# sgcl::async::watch\<T\>::receiver::changed

```cpp
auto changed() noexcept;
```

Waits for a version newer than the one seen, and marks the newest seen when it comes; a version there already ends
the wait at once. The value is then read by [load](load.md), which reads the newest one: the versions sent between
two waits are skipped, never the last. The wait ends too when the watch is closed and nothing newer came. An
[operation](../operation/README.md): `co_await r.changed()` in a task, which holds no thread while it waits;
`r.changed().wait()` on a thread, which blocks.

A wait that finds nothing newer takes the round of the cell, the list of waits the next send closes (made by the
first receiver that waits, shared by the others), looks at the version once more and puts its wait on the round: a
task's wait is a node in its awaiter, in the task's frame, a thread's a node of its own.

## Parameters

None.

## Return value

The operation, nodiscard; carried out, `true` when a newer version came, `false` when the watch is closed and the
receiver has seen its last value.

## Complexity

Constant: two atomic loads when a change is there; otherwise the round (one managed object, when no receiver waits
for the version yet) and a compare-exchange on its list.

## Exceptions

None: making the operation throws nothing, and the wait wakes nobody.

## Notes

A task that awaits the operation must have a managed frame ([README: Coroutines](../README.md#coroutines)), and the
receiver lives while the wait does: a local of the task, or a parameter it took by value.

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
same sweep, `changed().wait()` gives `false` at once, as on a closed watch with no change: nothing of its state is
read ([the rules of core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<int> count_changes(async::watch<bool>::receiver healthy) {
    int downs = 0;
    while (co_await healthy.changed()) {
        if (!*healthy.load()) {
            ++downs;
        }
    }
    co_return downs;
}

int main() {
    async::watch<bool> healthy(true);
    async::task<int> counter = async::spawn(count_changes(healthy.subscribe()));
    healthy.send(false);
    healthy.close();
    println("{}", counter.wait());
}
```

Output:

```text
1
```

## See also

- [on_changed](on_changed.md): the wait as a case of a select
- [has_changed](has_changed.md): the same question without the wait
- [sgcl::async::watch\<T\>::receiver](README.md)
