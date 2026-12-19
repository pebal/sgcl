[sgcl](../../README.md) › [io](../README.md) › [simulated_disk](README.md)

# sgcl::io::simulated_disk::run

```cpp
template<class T>
async::task<T> run(async::task<T> t) const;
```

Returns a task that runs `t` on this disk, installed or not: its paths are the disk's, and so are those of
every task it starts and every blocking job it submits (the async forms of io's calls). Two disks serve two tasks at
once this way, as two machines of a simulation.

## Parameters

| Parameter | Description |
|---|---|
| `t` | the task, not yet started |

## Return value

A task with `t`'s value.

## Complexity

Constant.

## Exceptions

None. What `t` throws, the returned task throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::simulated_disk a, b;
    a.add_file("/name", "disk a");
    b.add_file("/name", "disk b");
    auto read_name = []() -> async::task<string> {
        co_return *co_await io::async_read_text("/name");
    };
    println("{}", a.run(read_name()).wait());
    println("{}", b.run(read_name()).wait());
}
```

Output:

```text
disk a
disk b
```

## See also

- [sgcl::io::simulated_disk](README.md)
