[sgcl](../README.md) › [slog](README.md)

# sgcl::slog::fanout

```cpp
#include <sgcl/slog/logger.h>   // or <sgcl/slog.h>

namespace sgcl::slog {
    logger fanout(const vector<logger>& loggers) noexcept;
}
```

Returns one logger over several, Go 1.26's `slog.NewMultiHandler`: a record goes to each logger whose level takes it,
written by that logger as it writes — its output, text or JSON, its own attributes, its batches. JSON lines to a file
from `debug` and text on the console from `warn`, from one call. [with](logger/with.md) and [group](logger/group.md) of
the fanout are each logger's; its [enabled](logger/enabled.md) is true when one of them takes the level; its
[flush](logger/flush.md) flushes each and its [dropped](logger/dropped.md) is their sum. A fanout of none takes nothing.

## Parameters

| Parameter | Description |
|---|---|
| `loggers` | the loggers, each with its level |

## Return value

The logger.

## Complexity

Linear in the loggers; a record is each logger's cost.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    io::buffer file;
    slog::logger log = slog::fanout({
        slog::logger(slog::options{.out = file, .level = slog::level::debug, .json = true, .utc = true}),
        slog::logger(slog::options{.out = io::stdout, .level = slog::level::warn}),
    });
    log.debug("cache miss", "key", "user:7");
    log.warn("disk low", "free", "2 GB");
    println("{} lines in the file", file.text().as_string_view().find("disk low") != std::string_view::npos ? 2 : 1);
}
```

Sample output:

```text
time=2026-10-06T16:36:21.215+02:00 level=WARN msg="disk low" free="2 GB"
2 lines in the file
```

## See also

- [logger](logger/README.md)
- [options](options.md)
