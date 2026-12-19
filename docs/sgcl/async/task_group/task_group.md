[sgcl](../../README.md) › [async](../README.md) › [task_group](README.md)

# sgcl::async::task_group::task_group

```cpp
explicit task_group(const stop_token& parent = stop_token());    // (1)
explicit task_group(size_t limit);                               // (2)
task_group(const stop_token& parent, size_t limit);              // (3)
task_group(const task_group&) = delete;                          // (4)
```

1. A scope under `parent`: its own [stop_source](../stop_source/README.md) is made a child of the source the token belongs
   to, stopped with it, and at once when it is stopped already. An empty token, the default, makes a scope on its
   own, stopped only by its children's exceptions, by [request_stop](request_stop.md) and by its end.
2. A scope on its own that runs at most `limit` children at once, errgroup's `SetLimit`: a child [go](go.md) starts
   past the limit waits for a slot inside the group. A `limit` of 0 is no limit.
3. The same under `parent`.
4. A group is not copyable, and not movable: a scope has one place.

## Parameters

| Parameter | Description |
|---|---|
| `parent` | the token whose stop stops the scope; an empty token for a scope on its own |
| `limit` | the most children running at once; 0 for no limit |

## Complexity

Constant: the group's state on the managed heap, and the registration of its source with the parent's.

## Exceptions

`std::system_error` when the registration with the parent completes a stop of the parent's that wakes a waiting
task, the wake must start the scheduler's workers and a thread cannot be started
([README: The rules](../README.md#the-rules), 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::stop_source request;
    async::task_group alone;
    async::task_group under(request.token());
    request.request_stop();  // the parent's stop stops the scope under it
    println("{} {}", alone.stop_requested(), under.stop_requested());

    async::task_group late(request.token());  // under a stopped token: stopped at once
    println("{}", late.stop_requested());

    async::task_group four(4);
    println("{}", four.limit());
}
```

Output:

```text
false true
true
4
```

## See also

- [token](token.md): the token the children are given
- [stop_source](../stop_source/README.md): a source made from a token
- [sgcl::async::task_group](README.md)
