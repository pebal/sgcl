[sgcl](../../README.md) › [encoding](../README.md) › [csv](../csv/README.md) › [writer](README.md)

# sgcl::encoding::csv::writer::flush, async_flush

```cpp
expected<void, io::error> flush() const;                       // (1)
async::task<expected<void, io::error>> async_flush() const;    // (2)
```

Hands the text gathered since the last flush to the stream, in one write, Go's `Flush` and `Error` together. The
writer's first mistake is reported here and kept: a field of a type with no text in CSV
([write](write.md)), whose `io::error` carries the code `encoding::errc::unsupported_value`, or a failed write of
the stream, as the stream reported it. Once the writer holds one, every flush returns it and writes nothing, and
what is written after it is dropped, not gathered: a long-running writer whose stream failed holds no more memory.
After a flush that writes, the writer keeps the room its text took, for the writes that follow, when it is 8 KiB
or less, and gives all of it back when it is more: after a flush a writer holds at most 8 KiB it does not use,
whatever it once gathered. What is not flushed stays with the writer, and one let go of keeps it until the
collector's sweep ([How it works](README.md#how-it-works)).

1. Writes on the thread that calls it.
2. The same in a task: the write is `co_await`ed, and the worker does other work meanwhile; on a thread,
   `w.async_flush().wait()`. The task holds the writer's state, not the handle. The text is copied for the write, so
   that a task let go of before the stream finishes leaves the stream nothing freed. What is written while the stream
   writes is kept for the next flush, and the room it takes with it until then.

- (1–2) One flush at a time, in order: a flush that finds the write of a task's flush still running waits for it
  to end, (1) blocking its thread, (2) suspended in its task, and then hands the stream what was written since, so
  every character reaches the stream once, in the order it was written. When that write fails, the flush that
  waited returns its error and writes nothing.

## How it works

While no task's write runs, the order costs a flush one look at a word of the writer's state. A task's flush takes
its turn and gives it back, an atomic operation each, and lets go of the text it copied for the stream before the
write starts, so that what is written meanwhile is what the next flush finds. A flush that comes while that write
runs waits in line, a thread blocked, a task suspended without its worker, and the end of the write wakes the first
in line; the flushes that wait are served in the order they came, and only they allocate (a place in the line).

## Parameters

None.

## Return value

Nothing, or the [io::error](../../io/error/README.md).

## Complexity

Linear in the length of the text gathered.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a
  task is made.
- (1) What the write of the stream under the writer throws.
- (2) What the write throws inside the task comes out of its `co_await`.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct bag {
    vector<int> items;

    void describe(field_list& f) {
        f.add("items", items);
    }
};

async::task<void> report(io::writer out) {
    encoding::csv::writer w(out);
    for (int i : {1, 2, 3}) {
        w.write({"line", to_string(i)});
        auto flushed = co_await w.async_flush();
        flushed.value();
    }
}

int main() {
    async::run(report(io::stdout));

    encoding::csv::writer w(io::stdout);
    w.write(bag{});
    auto flushed = w.flush();
    println("{}", flushed.error().message());
    println("{}", flushed.error().code() == encoding::errc::unsupported_value);
}
```

Output:

```text
line,1
line,2
line,3
csv: /items: a value CSV has no text for: unsupported value
true
```

## See also

- [write](write.md): a record gathered
- [io::error](../../io/error/README.md): the stream's error
- [sgcl::encoding::csv::writer](README.md)
