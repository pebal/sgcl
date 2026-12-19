[sgcl](../../README.md) › [async](../README.md) › [watch](../watch/README.md) › [receiver](README.md)

# sgcl::async::watch\<T\>::receiver::on_changed

```cpp
template<class F>
auto on_changed(F f);
```

A wait for a change as a case of a [select](../select.md): the case is served when a version newer than the one seen
is there, or when the watch is closed, and its body `f` is called then, after the newest version is marked seen. A
body that takes nothing is called only on a change; one that takes a `bool` is called on the close too, with
`false`. The change is marked seen when the case is served, not when it is made: another case of the select may win,
and then nothing is marked.

When a change is there or the watch is closed, the case is served at once. Otherwise it waits on a channel of signals
the round of the cell makes for its select cases and closes with itself, at the next send.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the body of the case: `void()`, or `void(bool)`, given whether a change came |

## Return value

The case, a `changed_case` over the body, to be passed to [select](../select.md) by value. Nothing is marked until the
select is carried out, and a case is for one select.

## Complexity

Constant: at most two managed objects, the round, when no receiver waits for the version yet, and its channel of
the select cases, when no case waits on it yet.

## Exceptions

What the move constructor of `F` throws. When the case is served, what the body throws comes out of the select.

## Notes

The receiver is read by one thread or task at a time and lives while the select does: one case of it per select.

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
same sweep, a select serves the case at once, as a closed watch's, with no change: nothing of its state is read ([the
rules of core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<const char*> next_event(async::watch<int>::receiver limit, async::channel<int> jobs) {
    const char* what = "";
    co_await async::select(
        limit.on_changed([&](bool changed) { what = changed ? "new limit" : "closed"; }),
        jobs.on_receive([&](int) { what = "job"; }));
    co_return what;
}

int main() {
    async::watch<int> limit(1);
    async::channel<int> jobs(4);
    async::watch<int>::receiver r = limit.subscribe();
    limit.send(10);
    println("{}", async::spawn(next_event(r, jobs)).wait());
    jobs.send(1).wait();
    println("{}", async::spawn(next_event(limit.subscribe(), jobs)).wait());
    limit.close();
    println("{}", async::spawn(next_event(limit.subscribe(), jobs)).wait());
}
```

Output:

```text
new limit
job
closed
```

## See also

- [changed](changed.md): the wait alone
- [select](../select.md): the wait over the cases
- [sgcl::async::watch\<T\>::receiver](README.md)
