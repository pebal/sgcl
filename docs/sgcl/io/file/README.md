[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::file

```cpp
#include <sgcl/io/file.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class file final
    : public mixin::reader<file>
    , public mixin::seeker<file>
    , public mixin::writer<file> {
    public:
        using families = sgcl::families<family::closer, family::reader, family::reader_at,
                                        family::seeker, family::writer, family::writer_at>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::file` is one class for every descriptor — a regular file, a pipe, a terminal, later a socket — a stream with
a position. A read or a write is the system call on the descriptor. The asynchronous form of an operation goes one of
two ways, chosen when the file is made: a regular file's (and a terminal's, and on macOS a FIFO's) runs the call on the
[blocking pool](../../async/spawn_blocking.md), a disk having no readiness to wait for; a non-blocking descriptor's (a
pipe from [pipe](../pipe.md), a socket) waits for readiness on the [reactor](../../async/readable.md) and makes the call
when it will not block, and the synchronous form on such a descriptor polls instead. [read_at](read_at.md) and
[write_at](write_at.md) are `pread` and `pwrite`: the position given, the file's own untouched, so that tasks share a
file without a seek between them.

A `file` is a handle of one word, a `tracked_ptr` to the object inside, as a [string](../../core/string/README.md) is: a copy
is the same file (one descriptor, one position), and passed by value into a task it keeps the file alive for as
long as the task runs. `io::file f = io::open(p);` takes the file out of the `expected`, and throws its error when
there is none ([expected](../../core/expected/README.md)); `auto opened = io::open(p); if (!opened) ...` is the form that
looks at the failure.

Against `std::fstream`: no buffer of its own (a [buffered_reader](../buffered_reader/README.md) or a
[buffered_writer](../buffered_writer/README.md) goes over it), no formatting, the errors returned as values, a copy that
shares the file instead of none, and an `async_` form, for a task, of the operations that wait. Against Go's
`os.File`: the same class for every descriptor and the same operations (`ReadAt`, `WriteAt`, `Seek`, `Sync`,
`Truncate`, `Stat`, `Chmod` are [read_at](read_at.md), [write_at](write_at.md), [seek](seek.md),
[sync](sync.md), [truncate](truncate.md), [stat](stat.md), [chmod](chmod.md)); `os.Open`,
`os.Create`, `os.OpenFile` and `os.NewFile` are [open](../open.md) with its flags, [create](../create.md) and
[from_fd](../from_fd.md). Where a goroutine blocks in `Read`, a task writes `co_await f.async_read(b)`, served by the
pool for a regular file and by the reactor for a pipe or a socket.

## Rules

- Made by [open](../open.md), [create](../create.md), [temp_file](../temp_file.md), [from_fd](../from_fd.md),
  [pipe](../pipe.md) and their `async_` forms: a handle, which declares every family of a file
  ([the families of io](../family/README.md): a reader, a writer, a closer, a seeker, read and written at positions)
  and which every function of io takes as any of them. A `file` made by its default constructor holds none (`!f`),
  nor does a copy of one: `operator bool` and `==` work on it, and every other operation throws `std::logic_error`
  at the call, an async form before its task is made.
- A value made of a file (`io::reader in = f;`, [reader](../reader/README.md), [writer](../writer/README.md),
  [stream](../stream/README.md), [random_source](../random_source/README.md)) binds the file's state, not the
  handle: the handle may go first.
- [close](close.md) from any thread or task ends the file: no operation starts after it, and an operation waiting for
  readiness on the reactor in `read` or `write` wakes to `errc::closed`; one waiting in its system call (a terminal, on
  macOS a FIFO from [open](../open.md)) is not interrupted and ends when data, the end of file or the other end's close
  comes; one of a FIFO or pipe given non-blocking to `from_fd` on macOS, which waits at most 100 ms between tries, ends
  with `errc::closed` within 100 ms, until it is given to a child process ([command](../command/README.md)), which
  puts it in blocking mode. The descriptor is released by `close()` or, failing that, by the destructor on the
  collector's thread after the sweep that finds the file dead — later than the last use. A file that is done is closed;
  `close()` reports what the deferred one could not.
- [from_fd](../from_fd.md) leaves the descriptor's flags as they are: one that is non-blocking already is served by the
  reactor, any other by the pool; on macOS a non-blocking FIFO or pipe by the pool, its calls waiting in the call
  (macOS does not report a FIFO's readiness in full). [open](../open.md) makes a device non-blocking, and a FIFO on a
  system other than macOS; [pipe](../pipe.md) makes both ends so.
- An async read or write that runs on the blocking pool (a regular file, `read_at`, `write_at`) uses the slice
  where it lies, with no copy. The pool's thread may go on after the frame of a task let go of, and the slice holds
  its owner (a `string`, a `vector`, a [buffer](../buffer/README.md), any type of the library), so the memory lives
  as long.
- One task or thread at a time on the position; `read_at` and `write_at` from any number.

## How it works

Every operation reaches the state through the handle's one word, and its test for an empty handle is one comparison of
that word with null, on the word the call loads anyway. The throw is a call out of line, which an operation on a
handle that holds a file never makes: measured on [read](read.md) and [write](write.md) of
4 KB, neither is slower for the test.

A read or a write gives one system call at most `INT_MAX` bytes (0x7ffff000 on Linux), which macOS refuses past with
`EINVAL` and Linux cuts to: [read](read.md) and [read_at](read_at.md) of a file the system reads return at most that
many, as a read that returns fewer than asked (a file on a [simulated disk](../simulated_disk/README.md) has no such
cap); [write](write.md), [write_at](write_at.md) and [read_full](../mixin/reader/read_full.md) make as many calls as
they need. The cap is one comparison a call.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](file.md) | constructs the handle: no file, or a copy that is the same file |
| `(destructor)` | releases the handle; the descriptor is closed by `close`, or when the collector finds the file dead |
| [operator=](operator_assign.md) | makes the handle the same file as another |

#### Reading and writing

| Function | Description |
|---|---|
| [read, async_read](read.md) | reads what is available at the position |
| [write, async_write](write.md) | writes the whole of the data at the position |
| [read_at, async_read_at](read_at.md) | reads at an offset, the position untouched (`pread`) |
| [write_at, async_write_at](write_at.md) | writes at an offset, the position untouched (`pwrite`) |

#### Positioning

| Function | Description |
|---|---|
| [seek](seek.md) | moves the position (`lseek`) |
| [stream_size, size](stream_size.md) | the size of the file (`fstat`), the position kept |

#### File operations

| Function | Description |
|---|---|
| [close](close.md) | ends the file and gives the descriptor back |
| [is_closed](is_closed.md) | checks whether the file was closed |
| [sync, async_sync](sync.md) | waits until what was written is on the medium (`F_FULLFSYNC` on macOS, `fsync`) |
| [sync_data, async_sync_data](sync_data.md) | waits until the data is on the medium (`fdatasync`, `F_FULLFSYNC` on macOS) |
| [barrier, async_barrier](barrier.md) | orders the writes: those before it reach the medium first, with no wait (`F_BARRIERFSYNC`) |
| [allocate, async_allocate](allocate.md) | reserves the blocks of a size, the file made at least that long |
| [truncate, async_truncate](truncate.md) | changes the size of the file (`ftruncate`) |
| [stat](stat.md) | what is known of the file (`fstat`) |
| [chmod, async_chmod](chmod.md) | changes the permissions of the file (`fchmod`) |
| [chown, async_chown](chown.md) | changes the owner and the group of the file (`fchown`) |

#### Observers

| Function | Description |
|---|---|
| [fd](fd.md) | the descriptor, `-1` when closed |
| [path](path.md) | the path the file was opened with, or the name given to `from_fd` |
| [is_nonblocking](is_nonblocking.md) | checks whether the async operations wait on the reactor |
| [operator bool](operator_bool.md) | checks whether the handle holds a file |

#### From io::mixin::reader

[mixin::reader](../mixin/reader/README.md): the algorithms of io over this file, each with its `async_` form, over
a value of the file's state.

| Function | Description |
|---|---|
| [read_full, async_read_full](../mixin/reader/read_full.md) | fills the whole buffer, or says why not |
| [read_all, async_read_all](../mixin/reader/read_all.md) | reads to the end, into a `vector<byte>` |
| [read_all_text, async_read_all_text](../mixin/reader/read_all_text.md) | reads to the end, into a `string` |
| [copy_to, async_copy_to](../mixin/reader/copy_to.md) | copies everything to the end into a writer |

#### From io::mixin::seeker

[mixin::seeker](../mixin/seeker/README.md), over [seek](seek.md); its `stream_size` is hidden by the file's own,
by `fstat`.

| Function | Description |
|---|---|
| [tell](../mixin/seeker/tell.md) | the position |
| [rewind](../mixin/seeker/rewind.md) | moves the position to the beginning |

#### From io::mixin::writer

[mixin::writer](../mixin/writer/README.md): the overloads of `write` and `async_write` beside the file's own.

| Function | Description |
|---|---|
| [write, async_write](../mixin/writer/write.md) | writes a text (a `string`, a slice of one, a literal, a `std::string_view`) or one byte |
| [copy_from, async_copy_from](../mixin/writer/copy_from.md) | copies everything from a reader to its end into the file |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same file |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

// Copies a file through the pool without holding a worker, then reads the copy back through a
// pipe; the failures returned, not thrown. By value: a task copies its parameters into its frame
async::task<expected<size_t, io::error>> roundtrip(string src, string dst) {
    auto in = co_await io::async_open(src);
    if (!in) co_return unexpected(in.error());
    auto out = co_await io::async_create(dst);
    if (!out) co_return unexpected(out.error());
    auto n = co_await in->async_copy_to(*out);  // reads and writes on the blocking pool
    if (!n) co_return n;
    // a file's close never waits
    if (auto done = out->close(); !done) println("{}", done.error().message());

    auto ends = io::pipe();  // a pipe: both ends on the reactor
    if (!ends) co_return unexpected(ends.error());
    async::go([sending = ends->write, dst]() -> async::task<> {
        auto data = co_await io::async_read_file(dst);
        if (data) co_await sending.async_write(data);
        // the reader sees the end
        if (auto done = sending.close(); !done) println("{}", done.error().message());
    });
    auto back = co_await ends->read.async_read_all();  // suspended until the writer is done
    if (!back) co_return unexpected(back.error());
    co_return back->size();
}

int main() {
    io::write_file("notes.txt", "one\ntwo\nthree\n");
    auto n = async::run(roundtrip("notes.txt", "notes.copy"));
    if (!n) {
        eprintln(n.error().message());
        return 1;
    }
    println("{} bytes", *n);
    println("{}", async::run(roundtrip("missing.txt", "x")).error().message());
}
```

Output:

```text
14 bytes
open missing.txt: No such file or directory
```

## See also

- [open](../open.md), [create](../create.md), [pipe](../pipe.md), [from_fd](../from_fd.md), [temp_file](../temp_file.md): what
  makes a file
- [read_file](../read_file.md), [read_text](../read_text.md), [write_file](../write_file.md),
  [append_file](../append_file.md): a whole file in one call
- [buffered_reader](../buffered_reader/README.md), [buffered_writer](../buffered_writer/README.md): lines and blocks over a file
- [file_info](../file_info/README.md), [permissions](../permissions.md), [stat](../stat.md): what [stat](stat.md) returns, the
  file system's side
- [map](../map.md): a file mapped into memory
- [spawn_blocking](../../async/spawn_blocking.md), [reactor](../../async/readable.md): where the async forms wait
- `tests/io/box.cpp`: `box<io::file>` from `open` and from a handle (a copy of it, the same state), from an
  `expected` holding an error (the exception), `box<io::buffered_reader>` made in place, `box<io::buffer>` in
  a `std::vector` and in a global through collections.
- `tests/io/file.cpp`: create/write/read, the flags, `seek`/`read_at`/`truncate`/`stat`, a buffered file,
  `temp_file`, a pipe read by polling, the pool and the reactor from a task, a writer blocked by a full pipe, a file
  closed through an `io::reader` and through a `buffered_reader`, the handle (copies, a stream of a temporary, a
  `root_ptr` to it).
