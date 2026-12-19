[sgcl](../README.md) › [io](README.md)

# sgcl::io::follow

```cpp
#include <sgcl/io/follow.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<follower, error> follow(const string& path, const follow_options& o = {},
                                     async::stop_token stop = {});
}
```

Follows a file as it grows, through its rotations: `tail -F`. The [follower](follower/README.md) it returns is a reader
whose read gives what the file holds past what was read and, at the end, waits for more instead of returning 0; an
[io::buffered_reader](buffered_reader/README.md) over it gives the lines of a log as they are written. A rotation is
followed — a new file at the path (logrotate's rename and create: the file's device and inode differ) or the file cut
below what was read (copytruncate) — and no line is lost to it: the old file is read to its end first, then the new one
from its start. By default the file is read from its end at the call, and a path that is not there is waited for
([follow_options](follow_options.md)).

Call it on any thread; the follower's reads wait on the thread that calls `read`, and in a task with `async_read`.
`stop` ends the follower as its [close](follower/close.md) does: a read in progress and every later one give 0, the
end of the stream.

## How it works

The path's directory is watched by [io::watch](watch.md) (not recursively), its events filtered to the file's name,
and the file is also looked at every `poll` (one second by default) for what events miss: a network file system, a
system without a watch. On macOS two kqueue notes, registered on the [reactor](../async/readable.md)'s queue, wake
the follower besides, whether or not FSEvents' daemon has delivered. One is on the file, on the descriptor the
follower holds already, and fires at a write, an append, a removal or a rename of the file. The kernel tells only of
what comes after a note is registered, so a look that reaches the end of the file without a note arms one under the
follower's lock and then reads the end once more: a write after that read finds the note in place. The other is on
the directory, through a descriptor of its own opened for notes alone (`O_EVTONLY`) and never through a symbolic link
(`O_NOFOLLOW`; a directory swapped for one is left to the daemon and the poll), and fires when an entry is made,
removed or renamed in it: a new file at the path, or any other entry of the directory, each a look more. Each wake —
an event, a note, the poll, the close — takes the follower's lock and makes one `pread` at the offset into the
reader's buffer; a read that finds bytes returns them, so a writer's burst is read in as few calls as the buffer
allows. At the end of the file one `stat` of the path tells what happened: another device or inode is a new file at
the path, read from its start once the old one gave its last bytes, its own note armed before its end is read; a
size below the offset is a truncation, read again from 0; the same file, the same size is a wait for the next wake.

Costs: one `pread` a wake and one `stat` at each end of the file, no allocation per read that finds bytes; one thread of
the watch for all the watches of the process, as io::watch has. On macOS a wait that arms the file's note costs one
`pread` more and a registration with the reactor: a channel of the library of about 0.73 KB and a 16-byte record of the
reactor's. A look that finds data arms none, and the note is kept look after look until it fires (the file written,
removed or renamed), the file rotates or the follower closes, and only then made again; an idle follower keeps one,
whatever its poll. The directory's note is kept the same way, armed again only after it fired, with one `stat` of the
directory then. A follower holds the file's descriptor and its watch's (on macOS the directory's note, FSEvents' stream
and the pipe its callback writes to, and, while the stream runs, about one descriptor a directory of the path that
FSEvents opens itself: [watch](watch.md)): [close](follower/close.md) and the stop let go of the library's at once, the
file under the follower's lock, after a read in its system call, and release the stream, the framework closing its own
on its queue shortly after; a follower dropped without either lets go of them when the collector frees its state. Each
follower starts one task of the library for that, which waits on its stop and holds the follower's state weakly, so a
follower let go of is still collected. A call that fails once it has opened the file lets go of it as
[close](follower/close.md) does, before it returns or rethrows: one refused for want of a wake (`poll` 0 and no watch to
be had) closes the file and returns the error; one out of which `std::system_error` comes (its watch's start or its
task's, the scheduler's workers not to be made) closes the file and requests the stop, so a watch it started lets go of
its descriptors at its task's next run, the workers' next start, and the follower's task, queued for that start, finds
the stop and ends. The program holds nothing of a follow that failed, and no descriptor the library opened for it waits
for the collector; the framework closes FSEvents' own on its queue shortly after the stream's release. The task adds
about 2–5 µs to a follow (one with `close()` took 21–24 µs against 16–22 µs before, on the path without events, the
machine loaded), and its frame, about 150 bytes, is garbage from the follower's end until the collector's next cycle;
with a watch the start costs milliseconds (the system's stream), beside which the task is under 0.1 %. The latency of a
reader that caught up with the writer is, on macOS, the file's note, armed before the read that found the end:
milliseconds (2000 appends, each made 200 µs after the read before it, were read 27–30 µs after the append on average),
whether or not FSEvents' daemon, which may deliver nothing for minutes while the machine's file-system work keeps it
busy ([watch](watch.md)), has delivered. On Linux it is the watch's coalescing window,
[follow_options](follow_options.md)`::coalesce` (50 ms), or the poll's period where no event comes within it, which
`poll` 0 leaves to the events alone; without a watch, the poll's period. It is a latency, not a throughput: once woken,
a read takes all there is, and lines then cost what [read_line](buffered_reader/read_line.md) costs over a file (a line
of 64 bytes ~17 ns through a buffered_reader, the window aside). On the [simulated disk](simulated_disk/README.md) of
`sgcl::sim` no events come: the poll alone, on the run's clock.

A file read once to its end is [read_file](read_file.md) or [read_lines](read_lines.md); a directory's changes are
[watch](watch.md)'s.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file followed, as the program names it |
| `o` | where to start, whether a missing file is waited for, the poll and the coalescing window ([follow_options](follow_options.md)) |
| `stop` | a token whose stop ends the follower as [close](follower/close.md) does |

## Return value

The follower, or the [error](error/README.md), its operation `follow`: `ENOENT` for a path that is not there when
`wait_for_file` is false (`is_not_found()`), `EISDIR` for a directory, `EACCES` and the system's other errors of
opening the file; with `poll` 0, the error of the watch where none can be made (`ENOTSUP` on the simulated disk).
On an error the file the call opened is closed before it returns.

## Complexity

Constant: the file opened and its size taken, the watch made.

## Exceptions

`std::system_error` when a thread the call may start cannot be made: the reactor's, at the first watch of the
process, or a worker of the scheduler, for the follower's task; the file the call opened is closed at that throw
([How it works](#how-it-works)).

## Notes

On macOS the notes see what this machine's kernel does to the file and to its directory. A change made from another
machine on a network file system reaches no note: the poll finds it, within `poll`. The directory's note costs a
descriptor, let go of with the watch's at the close, the stop, or the collection of the follower's state; the file's
note costs none.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("app.log", "one\ntwo\n").value();
    io::follower log = io::follow("app.log", {.from_start = true}).value();
    io::buffered_reader lines(log);
    println("{}", **lines.read_line());
    println("{}", **lines.read_line());

    io::rename("app.log", "app.log.1").value();  // rotated: a new file at the path
    io::write_file("app.log", "three\n").value();
    println("{}", **lines.read_line());  // waits for it
    println("{}", log.rotations());
    log.close();
}
```

Output:

```text
one
two
three
1
```

## See also

- [follower](follower/README.md), [follow_options](follow_options.md)
- [watch](watch.md): the events of a directory
- [buffered_reader](buffered_reader/README.md): the lines of a reader
- [slog::rotating_file](../slog/rotating_file/README.md): a log that rotates itself
