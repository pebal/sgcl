[sgcl](../README.md) › [io](README.md)

# sgcl::io::follow_options

```cpp
#include <sgcl/io/follow.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct follow_options {
        bool from_start = false;
        bool wait_for_file = true;
        duration poll = second;
        duration coalesce = duration(std::chrono::milliseconds(50));
    };
}
```

How [follow](follow.md) follows a file: where it starts, whether it waits for a file that is not there, how often it
looks when no event comes, and how long the directory's events are gathered. A plain struct, filled by designated
initializers in the order of its fields: `io::follow(path, {.from_start = true, .poll = 5 * second})`.

## Member objects

| Member | Description |
|---|---|
| `from_start` | `true`: the file read from its first byte; `false`, the default, from its end at the call (`tail -F -n 0`) |
| `wait_for_file` | `true`, the default: a path that is not there is waited for, and read from its start when it comes (`tail -F`); `false`: [follow](follow.md) fails with `ENOENT` at once |
| `poll` | the period of the look at the file when no event comes: for a network file system and a system without [io::watch](watch.md); one second by default; 0: the events alone (on macOS with the notes of [follow](follow.md)) |
| `coalesce` | the coalescing window of the directory's watch ([watch_options](watch_options.md)`::coalesce`), 50 ms by default: on Linux a reader that caught up with the writer learns of new bytes this late once the system delivers the event, `poll` bounding it where none comes; on macOS the file's own note wakes the reader within milliseconds ([follow](follow.md)), and the window is that of FSEvents' events, which may take minutes under load ([watch](watch.md)). A latency, not a throughput: once woken, a read takes all there is |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto missing = io::follow("no-such.log", {.wait_for_file = false});
    println("{}", missing.error().is_not_found());

    io::write_file("app.log", "old\n").value();
    io::follower log = io::follow("app.log", {.poll = 200 * millisecond, .coalesce = 10 * millisecond}).value();
    println("{}", log.offset());  // from the end
    log.close();
}
```

Output:

```text
true
4
```

## See also

- [follow](follow.md)
- [follower](follower/README.md)
