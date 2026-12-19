[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::close, async_close

```cpp
expected<void, error> close() const;                       // (1)
async::task<expected<void, error>> async_close() const;    // (2)
```

Closes the stream: the class's own `close`, which every stream has (a stream is a [closer](../family/closer.md)),
releasing now what it holds and reporting the error a deferred close cannot.

1. Calls the class's `close`; of a class that has only `async_close`, its task is spawned and waited for here.
2. Returns a task that calls the class's `async_close`; of a class that has only `close`, the task runs it on the
   [blocking pool](../../async/spawn_blocking.md).

## Parameters

None.

## Return value

Nothing, or the error the class's close reports.

## Complexity

That of the class's close; for a half the value made, a task spawned and waited for (1), or a job on the blocking
pool (2).

## Exceptions

- (1–2) `std::logic_error` when the value is empty (default-constructed); (2) throws it at the call, before a task is
  made.
- (1) What the class's own `close` throws; for a class that has only `async_close`, what its task throws, rethrown
  by the wait.
- (2) The task's own exceptions are the task's: its `co_await` rethrows them.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<bool> close_later(io::stream s) {
    auto done = co_await s.async_close();  // close alone: run on the blocking pool
    co_return done.has_value();
}

int main() {
    io::file f = io::create("close.bin").value();
    io::stream s = f;
    println("{}", s.close().has_value());
    println("{}", f.is_closed());
    io::file g = io::create("close2.bin").value();
    println("{} {}", async::run(close_later(g)), g.is_closed());
}
```

Output:

```text
true
true
true true
```

## See also

- [io::reader::close](../reader/close.md), [io::writer::close](../writer/close.md): the same through one half
- [file::close](../file/close.md): the close of a file
- [sgcl::io::stream](README.md)
