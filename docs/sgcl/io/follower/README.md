[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::follower

```cpp
#include <sgcl/io/follow.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class follower : public mixin::reader<follower> {
    public:
        using families = sgcl::families<family::reader>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::follower` is a file read as it grows, through its rotations, as [follow](../follow.md) makes it: `tail -F`
as a reader. Its [read](read.md) gives the bytes past what was read and, at the end of the file, waits for more
instead of returning 0, so the stream has no end until [close](close.md), the stop token given to `follow` or the end
of the program, at which a read that comes to the end of the file gives 0 as after the stop ([read](read.md)). An
[io::buffered_reader](../buffered_reader/README.md) over it gives the lines as the writer writes them. A rotation — a
new file at the path, or the file cut below what was read — is followed after the old file is read to its end;
[rotations](rotations.md) counts them. Go's standard library has no counterpart (the `hpcloud/tail` package is the
usual one).

## Rules

- A handle of one word: the copies are the same follower, one offset among them. It is made by
  [follow](../follow.md) only, which allocates its state. A value made of it (`io::reader in = f;`, an
  `io::buffered_reader(f)`) binds the state, not the handle: the handle may go first. It is a
  [req::handle](../../core/req/handle.md), so an [atomic](../../core/atomic-handle/README.md) of it compares and swaps
  by identity; having no default, the atomic is made from a follower.
- [close](close.md) lets go at once of the watch and the file, and so does the stop of the token given to `follow`;
  a follower dropped without either lets go of them when the collector frees its state.
- It declares a reader and no closer: its [close](close.md) returns nothing, so it is not an `io::stream`.
- One reader at a time, as on any stream; [close](close.md), [path](path.md), [offset](offset.md) and
  [rotations](rotations.md) from any thread.
- The algorithms of the reader mixin that read to the end (`read_all`, `copy_to`) end only at the close.

## How it works

The mechanism — a watch of the directory plus a poll, on macOS the kernel's notes on the file and its directory
besides, one `pread` a wake, one `stat` of the path at each end of the file — and its costs are
[follow](../follow.md)'s, in its section "How it works".

## Member functions

| Function | Description |
|---|---|
| [read, async_read](read.md) | reads the bytes past the offset, waiting at the end for more |
| [close](close.md) | ends the stream and lets go of the watch and the file |
| [path](path.md) | the path as given |
| [offset](offset.md) | the offset read to in the file followed now |
| [rotations](rotations.md) | the files followed after the first |

#### From io::mixin::reader

The rest of what a reader does, each an algorithm of io over this stream ([mixin::reader](../mixin/reader/README.md)).

| Function | Description |
|---|---|
| [read_full, async_read_full](../mixin/reader/read_full.md) | fills the whole buffer, waiting for the writer |
| [read_all, async_read_all](../mixin/reader/read_all.md) | everything to the close, as bytes |
| [read_all_text, async_read_all_text](../mixin/reader/read_all_text.md) | everything to the close, as a string |
| [copy_to, async_copy_to](../mixin/reader/copy_to.md) | the stream to the close, written to a writer |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are of the same follower |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> tail(io::follower log, int count) {
    io::buffered_reader in(log);
    for (int i : range(count)) {
        auto line = co_await in.async_read_line();  // waits for the writer
        println("> {}", **line);
    }
}

int main() {
    io::write_file("app.log", "").value();
    io::follower log = io::follow("app.log").value();
    auto tailing = async::spawn(tail(log, 2));
    io::append_file("app.log", "started\n").value();
    io::append_file("app.log", "ready\n").value();
    tailing.wait();
    log.close();
}
```

Output:

```text
> started
> ready
```

## See also

- [follow](../follow.md), [follow_options](../follow_options.md)
- [buffered_reader](../buffered_reader/README.md)
- [reader](../reader/README.md)
