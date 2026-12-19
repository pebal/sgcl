[sgcl](../README.md) › [io](README.md)

# sgcl::io::watch

```cpp
#include <sgcl/io/watch.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<async::channel<watch_event>, error> watch(const string& path, const watch_options& options = {},
                                                       async::stop_token stop = {});
}
```

The changes of a file, or of the entries of a directory (its whole tree with `recursive`), made from the call on, as a
[channel](../async/channel/README.md) of [watch_event](watch_event.md)s: a task `co_await`s it, a thread receives on
it, a [select](../async/select.md) takes it as a case, as [async::signals](../async/signals.md) and
[size_changes](size_changes.md) give theirs. A change made just before the call may come too: on macOS a file written
right before `watch` may come as `created | modified | attribute`, on a quiet machine none written 200 ms or more
before, under load as far back as the system's daemon is behind ([How it works](#how-it-works)); a program that reads
the file at an event reads what it is, and one that counts the events may count that change. Each event names the
path under the path given (the system's real path, `/private/var/...` for `/var/...` on macOS, given back in the
program's form), what happened to it ([watch_op](watch_op.md), several or-ed), and whether it is a directory. The
events of a path within the coalescing interval of [watch_options](watch_options.md) are merged into one. Go has no
watch in its standard library (`fsnotify` is a module of its own). How soon a change comes is the system's: on macOS
its daemon may give a watch nothing for minutes under load, and the watch then sends nothing, which the program
cannot tell from no change; no time is promised for any event, the first included ([How it works](#how-it-works)).

Events lost to a full queue are found again. When the system's queue overflows under load, when it cannot name a path
(on macOS one past about 1000 bytes), or 65536 records wait for a receiver that fell behind, the watch lists again
what it watches, sends what differs from what it told (`created`,
`removed`, `modified`, `attribute`), then one event of `watch_op::overflow` whose path is the watched path as given:
what the lost events hid came before it, and a program that keeps its own picture of the directory needs to do nothing
more. An overflow with an empty path comes only when the watch cannot tell what changed: its listing would pass 32 MB,
the watched directory or file could not be read, a directory of a recursive watch could not be listed, or, on Linux,
could not be watched or held an entry that could not be stat'ed. The program then reads again what matters to it
([walk_dir](walk_dir.md)). The channel ends, closed, when `stop` is requested. A channel the program closes ends the
watch at once: what it holds of the system is let go of then, not at the next change. A watch still running when the
program ends (`main` returned: [async](../async/README.md#coroutines)) ends as at its stop the next time its task
comes back from waiting for a change: it then lets go of what it holds and closes the channel. What it was sending
when the end began (the rest of a batch) is still sent before that, and a task that hands work to the
[blocking pool](../async/spawn_blocking.md) from then on (a rescan, the paths told folded into its listing) stays
suspended there, as every task that waits for a blocking job then does. A task asleep when the end begins and never
woken stays asleep, as every task does.

## How it works

On macOS the changes come from FSEvents, a stream of file events that the system's daemon delivers (`fseventsd`, one
for the machine, the events of every stream): the stream is given the coalescing interval as its latency, for which the
daemon holds a path's events back on purpose, and after the daemon's callback the library adds no wait of its own.
While the machine's file-system work keeps the daemon busy (builds, a program making and removing tens of thousands of
files), it falls behind, each stream by itself, a new stream's first event too: beside builds an event came 6–15 s
after its change; to a stream made right after 20 000 files were made and removed the first came after 250 s; with the
daemon at nearly two cores, a stream got no event at all in 300 s while another process's stream got its files in
0.1–17 s, and a stream of a file written every 10 s for 25 minutes had 37 of its 151 files still undelivered when it
ended. While the daemon gives a watch nothing, the watch sends nothing, and nothing in the library tells that from no
change: no time is promised for an event, the first included, and a change the daemon does not deliver and flags no
loss for is not found. No option of the watch shortens that delay, which is the daemon's. This holds for as long as
the daemon is the watch's only source of events; lifting it would take a second source that does not go through the
daemon — the kernel's note on each watched directory (kqueue's, which came within a few milliseconds beside the same
delays), a descriptor a directory, the paths then found by comparing listings, as the rescan below does.

A new stream may also get the events of a change the daemon had not yet passed on when the stream began. On a quiet
machine, a write made just before the call came: in 34 of 40 watches each started right after its file was written,
as `created | modified | attribute`. No write made 200 ms or more before the call came: none in 20 watches started
200 ms after the write, and none in 20 started a second after. The coalescing interval does not change this: with an
interval of 50 ms or of 1 s, a write made just before came 7 times in 8, and one made 200 ms or 500 ms before never
came. Under load the events reach back as far as the daemon is behind, and the delays above show how far that can be.
The watch sends such an event as it comes, never filtered: an event cannot be told from one of a change made after
the call with the same size and times, so dropping it would risk dropping a real change. On Linux inotify's queue
holds only what happens after its watch is added.

A path the daemon cannot name, past about 1000 bytes (a file at the end of a 1023-byte path never came under its own
path), comes as the stream's flag of a rescan on an ancestor, which the watch answers as a loss: the rescan below finds
the file (`created` for a new one) and the overflow naming the watched path follows. A file is watched through its
directory, the events filtered to it. The stream is asked to tell when the watched path itself is moved or removed, for
which FSEvents opens descriptors of its own, on the watched path and on each directory above it, while the stream runs:
a watch costs about one descriptor a directory of its path (a path 10 levels deep took 14). The library's own
descriptors (the pipe; for the watches of [watch_text_files](watch_text_files.md), [follow](follow.md) and
[net::http::live_reload](../net/http/live_reload/README.md), their notes too) are closed and the stream released when
the watch ends — at the stop, or at once when the program closes the channel; the framework closes its own on its queue
shortly after the release, not by the time the release returns. The stream and the pipe its callback writes to are
opened in the call, before it returns, and handed to the watch's task at its first step. When that task cannot be
started (the scheduler's workers cannot be made: `std::system_error` out of the call), the stream is released and the
pipe closed at the throw, never left to the collector, the framework's descriptors following shortly after, and the
task, which the scheduler has queued for its workers' next start, ends there at its first step with nothing to release;
had another thread started the workers meanwhile and the task taken them, the call stops the watch and the task releases
them as it ends. The hand-over costs one atomic exchange at the task's start. On Linux the changes come from inotify,
the kernel's queue with no daemon between: a watch per directory, the new ones of a recursive watch added as they come,
and the library's task waits the coalescing interval after the first record; the Linux side is written from the system's
documentation and not yet run. On Windows `watch` returns `ENOTSUP`: `ReadDirectoryChangesW` is not yet connected. The
system's side touches nothing of the library's: it leaves plain records and wakes a task of the library on the
[reactor](../async/readable.md), which merges, maps and sends. The channel holds 64 events: a receiver that falls behind
holds the events back, the records wait in plain memory, and past 65536 of them the rest are lost, as when the system's
own queue overflows.

To find what lost events hid, the watch keeps a listing of what it watches: each entry's path, type, size and times, in
path order, a path kept as the bytes it does not share with the one before — 40 bytes an entry and about its name (a
directory of 50 000 files: 2 MB), plain memory released when the watch ends. A watched file is its one entry, one
`lstat`; links are not followed. The listing is made in the call, after the system's watch has started, so a change made
after `watch` returns is either in it or comes as an event; a listing made later, on another thread, would leave a
window in which a change whose event is lost is never found. This is the call's cost: on macOS the listing adds
40–100 ms to the start of a directory of 50 000 files, by the system's load. What is read counts against the 32 MB with
the listing made so far while each directory is read, not after: past it the rest is not read and the watch keeps no
listing: while it reads, it holds up to about three times the budget (the listing being read beside the listing made
from it), never what the tree's size would take. The paths the watch tells the program are kept until they are folded
into the listing on the [blocking pool](../async/spawn_blocking.md), which happens when their bytes reach the listing's
own, at least 256 KB: what they hold stays within about two and a half times the larger of the two, whatever the
paths' lengths. An event that is not lost adds no listing.

At a loss the watch lists again on the blocking pool — on Linux each directory of a recursive watch given its watch
before it is listed, so nothing made in it afterwards goes unheard — and compares the two listings in one pass over
both: a path only in the new one is `created`, only in the old one `removed`, a file of another size or modification
time `modified`, an entry whose change time alone moved `attribute`, an entry of another type `removed | created`, in
path order, each path once; a directory removed while the rescan walks is `removed` with what was under it, and the
rescan stays whole. The changes go out a piece at a time, 64 KB of records each, made on the blocking pool and sent
before the next is made: beyond the two listings, a rescan holds one piece, however many paths changed and however long
they are, and a receiver that falls behind holds the rescan back as it holds the events. A file the watch told of since
its last listing, and knows made (found by a listing, or told `created`), may come once more as `modified`. A path it
told of only as changed (`modified`, `attribute`) and never told made — the event of its creation lost, as macOS may
tell one file's creation in two events and the one saying `created` be the one lost — comes as `created`, however many
times the paths told were folded into the listing meanwhile (a file as `created | modified`), as does a path told
removed and then only changed, and one whose last event left it open (a rename, a creation and a removal together): the
rescan sends a superset of what changed, never less. What was undone while events were lost (a file made and removed)
does not show, and a file written with its size and modification time kept shows by its change time, as `attribute`. The
events that arrived come before the rescan's. A rescan of 50 000 files with its comparison takes 64–99 ms; a change
whose event was lost comes that much later than the others.

[walk_dir](walk_dir.md) gives what is there now, once; [watch_text_files](watch_text_files.md) keeps the text files of a
tree read; [follow](follow.md) reads a file as it grows. These two read again at any change, a lost event among them, so
they keep no listing: nothing is listed at their start and nothing is kept an entry. On macOS they and
[net::http::live_reload](../net/http/live_reload/README.md), which need a wake and no path, are also woken by the
kernel's note on each directory they watch, up to 256 a watch, within milliseconds whatever the daemon does, the
directories listed and opened for it without following a symbolic link ([watch_text_files](watch_text_files.md));
`watch` itself, whose events name the paths, stays on FSEvents alone.

## Parameters

| Parameter | Description |
|---|---|
| `path` | a file or a directory |
| `options` | recursive or not, the coalescing interval ([watch_options](watch_options.md)) |
| `stop` | ends the watch; none by default (it ends with its channel closed) |

## Return value

The channel of the events, or the [error](error/README.md), its operation `watch` and its path the one given:
`is_not_found()` for a path that is not there, `ENOTSUP` where the system has no watch of its own or refuses one, the
`errno` of the call otherwise. On Linux a recursive watch of a tree with a directory whose path is longer than the
system takes (`PATH_MAX`), which inotify cannot watch, is `ENAMETOOLONG` with that directory's real path; such a
directory made later in the tree is not watched, and an event of `watch_op::overflow` with an empty path says so.

## Complexity

Linear in what is watched for the call: one listing of it. Then the system's, per change; on Linux, a watch per
directory of a recursive tree. A loss: one listing and a comparison linear in both listings.

## Exceptions

`std::system_error` when a thread the call may start cannot be made: the reactor's, which its first use starts, or a
worker of the scheduler for the watch's task; what the call opened is let go of at that throw
([How it works](#how-it-works)).

## Notes

A rename comes as `renamed` on both names: no system pairs them portably, and a stat tells the new name (there) from
the old (gone). macOS merges the operations of a path that come close together into one event of several ops
(`created | modified`): read the ops as what happened, and the file for what it is now. A rename while events were
lost comes from the rescan as `removed` of the old name and `created` of the new one.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir("inbox");
    async::stop_source stop;
    async::channel<io::watch_event> changes = io::watch("inbox", {}, stop.token()).value();
    io::write_file("inbox/order-1.json", "{}");
    for (io::watch_event e : changes) {
        if (e.path == "inbox/order-1.json" && (e.ops & io::watch_op::created)) {
            println("{} arrived", e.path);
            break;
        }
    }
    stop.request_stop();
}
```

Output:

```text
inbox/order-1.json arrived
```

## See also

- [watch_event](watch_event.md), [watch_op](watch_op.md), [watch_options](watch_options.md)
- [async::stop_token](../async/stop_token/README.md): what ends it
- [walk_dir](walk_dir.md): what is there now
