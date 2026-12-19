[sgcl](../../README.md) › [io](../README.md) › [follower](README.md)

# sgcl::io::follower::close

```cpp
void close() const noexcept;
```

Ends the stream and lets go at once of what the follower holds of the system: a read that waits returns 0, and every
later read gives 0 at once, as at the end of a file. The stop is requested first, which ends the directory's watch and
releases its descriptors; then the followed file is closed under the follower's lock, so a read in its system call
finishes first, and the look after it reads no file. A second close does nothing. The stop token given to
[follow](../follow.md) ends the stream, the watch and the file the same way, at the stop: the follower's task that
waits on it closes the file under the lock, with no read needed.

A follower dropped without `close()` lets go of its watch and its file when the collector frees its state, which
requests the stop then: not at once, and not before the collector runs. `close()` is the way to free them at once.

## Parameters

None.

## Return value

None.

## Complexity

Constant: a stop requested and the file closed, after a read in its system call ends.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("app.log", "line\n").value();
    io::follower log = io::follow("app.log", {.from_start = true}).value();
    log.close();
    println("[{}]", log.read_all_text().value());  // the end, at the close
}
```

Output:

```text
[]
```

## See also

- [read, async_read](read.md)
- [sgcl::io::follower](README.md)
