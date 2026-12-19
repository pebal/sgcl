[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [writer](README.md)

# sgcl::encoding::json::writer::flush, async_flush

```cpp
expected<void, io::error> flush() const;                       // (1)
async::task<expected<void, io::error>> async_flush() const;    // (2)
```

Hands the text gathered since the last flush to the stream, in one write, and lets it go. An array or an object
still open is not a mistake: what there is is written, and the rest comes with a later flush. A mistake in the
structure made before is reported here, and nothing is written: neither what came after it nor what was gathered
before it. A failure of the stream is kept for good, and every later flush reports it without writing; what was
gathered is let go, and what is written after it is dropped, not gathered, so a long-running writer whose stream
failed holds no more memory.

1. Writes on the thread that calls it.
2. The same in a task: `co_await w.async_flush()`; on a thread, `w.async_flush().wait()`. The task holds the writer's
   state, not the handle. The text is copied into a managed block the write holds, so a stream that writes on the
   blocking pool never touches memory the task let go of. What is written while the stream writes is kept for the
   next flush, and the room it takes with it until then.

- (1–2) One flush at a time, in order: a flush that finds the write of a task's flush still running waits for it
  to end, (1) blocking its thread, (2) suspended in its task, and then hands the stream what was written since, so
  every character reaches the stream once, in the order it was written. When that write fails, the flush that
  waited returns its error and writes nothing.

After a flush that writes, the writer keeps the room its text took, for the writes that follow, when it is 8 KiB or
less, and gives all of it back when it is more: after a flush a writer holds at most 8 KiB it does not use, whatever
it once gathered; the block of its open levels keeps its room when it is 16 KiB or less, or twice what is still open,
and is made again in the size of what is open, or of 8 KiB, when it is larger. What is not flushed stays with the
writer, and one let go of keeps it until the collector's sweep ([How it works](README.md#how-it-works)).

## How it works

While no task's write runs, the order costs a flush one look at a word of the writer's state. A task's flush takes
its turn and gives it back, an atomic operation each, and lets go of the text it copied for the stream before the
write starts, so that what is written meanwhile is what the next flush finds. A flush that comes while that write
runs waits in line, a thread blocked, a task suspended without its worker, and the end of the write wakes the first
in line; the flushes that wait are served in the order they came, and only they allocate (a place in the line).

## Parameters

None.

## Return value

Nothing, or the first error: the mistake in the structure, an `io::error` whose code is in the encoding category
([errc](../errc.md)`::syntax`, `unsupported_value`) and whose message says what it was; or the error of the
stream.

## Complexity

Linear in the length of the text gathered since the last flush.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a
  task is made.
- (1) What the write of the stream throws.
- (2) What the write of the stream throws inside the task comes out of its `co_await`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer log;
    encoding::json::writer out(log);
    for (int i : range(3)) {
        out.begin_object().key("n").value(i).end_object();
        if (i % 2 == 1) {
            out.flush();
            print("{}", log.text());
        }
    }
    println("{}", log.text().size());
    out.flush();
    println("{}", log.text().size());

    encoding::json::writer wrong(log);
    wrong.value(1).end_array().value(2);
    println(wrong.flush().error().message());
    println("{}", log.text().size());
}
```

Output:

```text
{"n":0}
{"n":1}
16
24
json: end_array without an open array: syntax error
24
```

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<void> report(io::writer out) {
    encoding::json::writer w(out);
    w.begin_object().key("status").value("ok").end_object();
    auto r = co_await w.async_flush();
    println("{}", r.has_value());
}

int main() {
    report(io::stdout).wait();
}
```

Output:

```text
{"status":"ok"}
true
```

## See also

- [(constructor)](json-writer.md): the stream the text goes to
- [io streams](../../io/README.md)
- [sgcl::encoding::json::writer](README.md)
