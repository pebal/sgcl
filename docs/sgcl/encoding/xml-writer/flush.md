[sgcl](../../README.md) › [encoding](../README.md) › [xml](../xml/README.md) › [writer](README.md)

# sgcl::encoding::xml::writer::flush, async_flush

```cpp
expected<void, io::error> flush() const;                       // (1)
async::task<expected<void, io::error>> async_flush() const;    // (2)
```

Writes what was gathered onto the stream, in one write, and starts gathering again: Go's `Encoder.Flush`. The stream
stays open. A large document is flushed between its parts, so that the writer holds one part at a time. After a flush
that writes, the writer keeps the room its text took, for the writes that follow, when it is 8 KiB or less, and gives
all of it back when it is more: after a flush a writer holds at most 8 KiB it does not use, whatever it once
gathered; the blocks of its open elements, of their names and of the attributes keep their room when it is 16 KiB or
less, or twice what is still open, and are made again in the size of what is open, or of 8 KiB, when they are larger.
What is not flushed stays with the writer, and one let go of keeps it until the collector's sweep ([How it
works](README.md#how-it-works)).

1. Writes on the thread that calls it.
2. The same in a task: `co_await w.async_flush()` gives the worker back while the stream waits; on a thread,
   `w.async_flush().wait()`. The task holds the writer's state, not the handle. What is written while the stream
   writes is kept for the next flush, and the room it takes with it until then.

- (1–2) One flush at a time, in order: a flush that finds the write of a task's flush still running waits for it
  to end, (1) blocking its thread, (2) suspended in its task, and then hands the stream what was written since, so
  every character reaches the stream once, in the order it was written. When that write fails, the flush that
  waited returns its error and writes nothing.

Once a mistake is kept ([last_error](last_error.md)), a flush writes nothing — not what was gathered before the
mistake either — and gives the mistake as an `io::error` of the `encoding` category, its code the
[errc](../errc.md) of the mistake. A failure of the stream is kept as well, and every flush after it gives it
again; it is no mistake of the document's, which [last_error](last_error.md) would give, but what is written after
it is dropped as after a mistake, not gathered, so a long-running writer whose stream failed holds no more memory.

## How it works

While no task's write runs, the order costs a flush one look at a word of the writer's state. A task's flush takes
its turn and gives it back, an atomic operation each, and lets go of the text it copied for the stream before the
write starts, so that what is written meanwhile is what the next flush finds. A flush that comes while that write
runs waits in line, a thread blocked, a task suspended without its worker, and the end of the write wakes the first
in line; the flushes that wait are served in the order they came, and only they allocate (a place in the line).

## Parameters

None.

## Return value

Nothing; otherwise the error of the stream, or the first mistake made as an `io::error`.

## Complexity

Linear in the length of what was gathered.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a
  task is made.
- (1) What the write of the stream throws.
- (2) What (1) throws, the task's `co_await` or `wait()` throws again.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> write_in_a_task() {
    encoding::xml::writer w(io::stdout);
    w.start("from").text("a task").end();
    auto done = co_await w.async_flush();
    println("\n{}", done.has_value());
}

int main() {
    encoding::xml::writer w(io::stdout);
    w.start("ok").end();
    println("{}", w.flush().has_value());

    w.start("a").text("t").attribute("late", "1").end();
    auto failed = w.flush();
    println(failed.error().message());

    write_in_a_task().wait();
}
```

Output:

```text
<ok/>true
encode xml: syntax error
<from>a task</from>
true
```

## See also

- [last_error](last_error.md): the first mistake, whole
- [sgcl::encoding::xml::writer](README.md)
