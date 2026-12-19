[sgcl](../../README.md) › [slog](../README.md) › [rotating_file](README.md)

# sgcl::slog::rotating_file::close

```cpp
expected<void, io::error> close() const noexcept;
```

Closes the current file and stops the SIGHUP watch: a write, a rotation or a reopen after it is `errc::closed`. A
second close does nothing. A file never closed is closed by the collector once nothing holds it.

With `reopen_on_sighup` the file's registration of SIGHUP is dropped before close returns; when it was the last
channel registered for SIGHUP, the signal gets back the disposition it had before the first registration
([async::signals](../../async/signals.md)), so no handler stays installed. A file let go of without close drops its
registration at the first SIGHUP after the collector has taken its state.

## Parameters

None.

## Return value

Nothing, or the `io::error` of the close.

## Complexity

Constant.

## Exceptions

None. Where the scheduler's workers cannot start, the watch's task is queued for their next start, where it
ends, and the file is closed and its registration dropped all the same.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    slog::rotating_file out = slog::rotating_file::open("app.log");
    if (auto done = out.close(); !done) println("{}", done.error().message());
    println("{}", out.write("late\n").error().is_closed());
}
```

Output:

```text
true
```

## See also

- [write](write.md)
- [sgcl::slog::rotating_file](README.md)
