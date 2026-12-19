[sgcl](../README.md) › [io](README.md)

# sgcl::io::watch_text_files

```cpp
#include <sgcl/io/text_files.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<async::watch<sorted_map<string, string>>, error> watch_text_files(
        const string& dir, const string& pattern, const watched_files_options& options = {},
        async::stop_token stop = {});
}
```

The text files of a directory kept current, for a program being written: the files of `dir` whose names match
`pattern` read now, as [read_text_files](read_text_files.md) reads them, then read again after each change under the
directory and sent as a new version of the [async::watch](../async/watch/README.md) when they differ. A later
reading that fails (a file saved half-way, not UTF-8) keeps the version before it and is handed to `on_error`
([watched_files_options](watched_files_options.md)) for as long as the work goes on; the first reading's error is
returned by the call itself, not handed to `on_error`. A server reloads
its templates from it ([txt::html_stencil_set](../txt/html_stencil_set/README.md)::parse of each version); in
production the files come from [embedded_fs](embedded_fs.md), read once.

The work ends at the first of three events, and the system's watch of the directory and the directory itself
([fs::close](fs/close.md) of the [dir_fs](dir_fs.md) the call made) are let go of then:

- `stop` requested: the watch is closed, its last version still readable;
- the program's [close](../async/watch/close.md) of the watch: at once, with no change under the directory needed;
- the watch let go of without either, no copy and no [receiver](../async/watch-receiver/README.md) of it left: when
  the collector finds it unreachable, whose sweep ends the work.

The call's two library tasks hold themselves by their waits — the directory's watch's task on the reactor, the
reading task on that watch's channel — and the reading task holds the watch and `on_error` only weakly: both stop holding
themselves at that end. So an object of the program that holds the watch, and that `on_error` holds in turn, is a
cycle the collector takes like any other.

## How it works

The call starts the watch of the directory's whole tree first, then makes the first reading: a save between the two is
in the first version or comes as a new one, never unseen until another change, and costs at most one reading more.
The call runs two tasks of the library. The [watch](watch.md)'s own waits on the reactor (for what the system hands
it, or for its stop) and sends the changes on its channel. The reading task waits on that channel, then sleeps
`coalesce` after the first change, takes every change that came meanwhile, and reads the files once again
([read_text_files](read_text_files.md): a listing per directory, a read per file) with blocking calls on its worker,
a thread of the library's scheduler; it alone calls `on_error`, on that worker, never on the reactor's thread or the
system's. A version is sent only when a file was added, removed or changed; the readers of the watch
([async::watch::receiver](../async/watch-receiver/README.md)) see the newest, and a slow one skips the versions between.
The cost of a save is one reading of the tree, not one per event; on macOS a save that a note wakes (below) is
usually read twice.

On macOS two sources wake the directory's watch. One is FSEvents, whose daemon names the paths: it holds a change
`coalesce` on purpose, and while the machine's file-system work keeps it busy (builds, a program making and removing
tens of thousands of files) it may deliver nothing to the watch for minutes ([watch](watch.md)). The other is the
kernel's: the watch holds a descriptor of each directory it watches, opened for notes alone (`O_EVTONLY`), with a
kqueue note on it, registered on the [reactor](../async/readable.md)'s queue, with no thread or queue of its own. A
directory's note fires when an entry is made, removed or renamed in it, and wakes the watch within milliseconds
whatever the daemon does: a save written beside the file and renamed over it, as most editors save, a file made, a
file removed. The notes cover the directory and its tree level by level, each directory's subdirectories in the order
of their names, at most 256 directories a watch. From the wake to the version sent the library takes the reading
task's `coalesce` and one reading: over 10 files with `coalesce` 20 ms, a save renamed over its file came as a
version 21–22 ms after it, against 32–34 ms through the daemon on time; through the daemon behind, seconds to
minutes. The daemon's records of a change a note woke for come later and make a second reading, which sends nothing
when the files are the same: about 1 MB more peak memory in that measurement, the garbage of that reading until the
collector's next cycle.

What no note sees waits for the daemon: a file written in place (an editor that saves into the file itself,
[write_file](write_file.md)), a change of a file's permissions, a change in a directory past the 256th. For those no
version is promised within any time: a change the daemon does not deliver is read with the next change that wakes
the watch, and stays unread until one comes.

A note's wait stays in the reactor until it fires or the watch ends, and is replaced only then. A wake by a note
arms every note again on a new channel of the library, about 0.73 KB, with one registration and a 16-byte record of
the reactor's a directory (82–86 µs for 256), before the directories are listed again and the files read, so a change
from then on is another wake. The waits the other directories held on the channel before are closed then, and the
reactor lets go of them at that directory's next sweep of closed waits, not at once: at most about 8 a directory. A
wake by FSEvents alone (a save in place, a change past the cap) keeps every note as it is and allocates nothing for
them; what it allocates is the wait for FSEvents' next records, which replaces the one that fired (a channel and a
record of the same sizes). So a watch keeps in the reactor one open wait a noted directory and one for FSEvents,
however many wakes came. A wake by a note, by the daemon's record of a directory or by a loss also lists the watched
directories again on the [blocking pool](../async/spawn_blocking.md) and matches the descriptors with what is there:
a directory new, or made again at a known path, is opened and noted on the current channel, one gone closed. The
listing goes level by level until it has found 256 directories, holding no more names than that: 0.4–0.7 ms for a
directory of 1000 files or a tree of 20 × 20 directories. The call makes the first listing and opens the descriptors
before it returns. The descriptors count against the process's limit of open files, which the runtime raises at its
start ([get_limit](get_limit.md)); a directory that cannot be opened is left to the daemon. They are closed when the
work ends (the stop, the close, the collection), never left to the collector.

A directory is listed and opened without following a symbolic link (`O_NOFOLLOW`), and one past the cap, whose
identity alone is taken, is stat'ed without following one (`lstat`); a link the listing finds is skipped. So a
directory swapped for a link to another place, between the listing that found it and its own listing or opening, is
neither listed nor noted and is left to the daemon: no note lies outside the tree. This does not catch a directory
higher up swapped for a link between its own listing and a descendant's: each directory is reached again by its path
from the root, so the descendant is then listed and noted through the link. Catching that would take each directory
opened from its parent's descriptor, the parents' descriptors held through the listing.

So on macOS the watch holds the notes' descriptors (a directory each, at most 256), FSEvents' stream and the pipe its
callback writes to (two descriptors), the directory's own, the root of the [dir_fs](dir_fs.md) the call made, and, while
the stream runs, FSEvents' own descriptors, on the directory and on each directory above it, about one a directory of
its path ([watch](watch.md)), which the framework opens and closes itself. The files are not among them: each reading
opens them and closes each as its reading ends, on the reading task's worker ([read_text_files](read_text_files.md)), so
none is held between readings or until a collection, however many readings the watch makes.

The call's start opens all of that before its tasks run. When a task cannot be started (the scheduler's workers cannot
be made: `std::system_error` out of the call), what it opened is let go of at that throw, never left to the collector,
and the task, which the scheduler has queued for its workers' next start, ends at its first step there. If the
directory's watch is what could not start, its stream, pipe and notes are released and the directory closed at the
throw. If the reading task could not start, the directory is closed and the watch stopped at the throw; the watch's own
task, already started, lets go of its stream, pipe and notes when it next runs, at the workers' next start. Had another
thread started the workers meanwhile, the task that took what was opened releases it as it ends, at once, its watch
stopped. In each case what the library opened is closed and the stream released where said; FSEvents' own descriptors
are the framework's to close, on its queue shortly after the release, not by the time the release returns. The cost is
one small managed object a call and one atomic exchange at each task's first step.

The watch keeps, for the reading task, a small object of the library with the stop of the directory's watch and
`on_error`; the reading task reaches the watch and `on_error` through weak pointers, locked for each version sent and
each error handed on. The watch's close, or that object's end in the sweep, requests the stop once: the directory's
watch's task ends and closes its channel, and the reading task closes the directory, closes the watch where the
program still holds it, and ends.

## Parameters

| Parameter | Description |
|---|---|
| `dir` | the directory of the disk |
| `pattern` | the glob the names match |
| `options` | the limits, the coalescing interval, the error's callback |
| `stop` | ends the work and closes the watch; none by default (the work ends with the watch's close or collection) |

## Return value

The watch, its first version the files now; or the error of [dir_fs](dir_fs.md) (`ENOTSUP` while a
[simulated disk](simulated_disk/README.md) is in use), of [watch](watch.md) or of the first reading
([read_text_files](read_text_files.md): `errc::limit_exceeded` past the limits, `errc::invalid_argument` for a file
that is not a regular file or not UTF-8). A later reading's error goes to `on_error`, with the same codes. On an
error the watch started and the directory are let go of before the call returns.

## Complexity

The first reading: as [read_text_files](read_text_files.md), and on macOS a listing of the tree's first 256
directories. Each change: one reading; on macOS a change a note wakes for usually two, and a listing of those
directories.

## Exceptions

`std::system_error` when a thread the call may start cannot be made: the reactor's, or a worker of the scheduler for
its tasks; what the call opened is let go of at that throw ([How it works](#how-it-works)).

## Notes

On macOS what wakes the watch within milliseconds is the kernel's note on a directory: an entry made, removed or
renamed in one of the tree's first 256 directories. A file written in place, a file's permissions, and every change
in a directory past the 256th are seen through FSEvents' daemon alone, which may be minutes behind under load or
deliver nothing ([watch](watch.md)), and no version is promised within any time for them. This holds while the notes
are on directories alone, at most 256 a watch, a descriptor each: a note on every file would see a save in place, at
a descriptor a file, against the process's limit of open files. The notes' descriptors are let go of with the rest of
the watch, at the stop, the close or the collection, and FSEvents' stream released then; the framework's own
descriptors, on the directory and the directories above it, follow shortly after, on its queue.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir("templates");
    io::write_file("templates/page.html", "<p>one</p>");
    async::stop_source stop;
    auto files = io::watch_text_files("templates", "*.html", {}, stop.token()).value();
    auto reader = files.subscribe();
    println("{}", reader.load()->begin()->second);
    io::write_file("templates/page.html", "<p>two</p>");
    reader.changed().wait();
    println("{}", reader.load()->begin()->second);
    stop.request_stop();
    return 0;
}
```

Output:

```text
<p>one</p>
<p>two</p>
```

## See also

- [read_text_files](read_text_files.md)
- [watched_files_options](watched_files_options.md)
- [watch](watch.md), [async::watch](../async/watch/README.md)
