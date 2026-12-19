[sgcl](../README.md) › [io](README.md)

# sgcl::io::get_limit

```cpp
#include <sgcl/io/limits.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<resource_limit, error> get_limit(resource r) noexcept;
}
```

Returns the soft and the hard limit of a [resource](resource.md) of the process now: `getrlimit`, Go's
`syscall.Getrlimit`, Python's `resource.getrlimit`.

The limit of open files the program reads is the one the runtime left: at its first start (the scheduler's
workers, the [blocking pool](../async/spawn_blocking.md) or the [reactor](../async/readable.md), whichever comes first)
it raises the soft limit of `resource::open_files` to the hard one, once, as Go does at the start of every program;
on macOS no higher than `kern.maxfilesperproc`, the system's limit of a process. macOS starts a program at 256, a
number kept for `select()`'s `fd_set` that the library never uses, and a server would pass it at its 250th
connection. A limit already at its target or above stays as it was. A child started by [command](command/README.md)
gets the soft limit the program had before the raise back before its `exec`, so a program of the old kind that a
higher limit would break never sees it; a limit the program sets itself with [set_limit](set_limit.md) is kept, by it
and by its children.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the resource |

## Return value

The limits, `resource_limit::unlimited` for the system's `RLIM_INFINITY`; or the [error](error/README.md):
`std::errc::invalid_argument` for a value outside the enumeration, `std::errc::not_supported` on Windows, which has
no such limits. The operation is `getrlimit`.

## Complexity

Constant: one call to the system.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> serve() {
    co_return;
}

int main() {
    async::spawn(serve()).wait();  // the runtime started: the limit raised
    io::resource_limit files = io::get_limit(io::resource::open_files).value();
    println("{} {}", files.soft > 256, files.soft <= files.hard);
}
```

Output:

```text
true true
```

## See also

- [set_limit](set_limit.md): sets the limits
- [resource](resource.md), [resource_limit](resource_limit.md)
- [command](command/README.md): a child, the limit of open files given back
