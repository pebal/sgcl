[sgcl](../../README.md) › [slog](../README.md)

# sgcl::slog::os_log_handler

```cpp
#include <sgcl/slog/os_log.h>   // or <sgcl/slog.h>

namespace sgcl::slog {
    class os_log_handler {
    public:
        using families = sgcl::families<family::handler>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::slog::os_log_handler` is a handler that writes the records into macOS's unified logging, under a subsystem and a
category: what Console.app shows and `log stream --predicate 'subsystem == "com.example.app"'` follows, the counterpart
of [journald](../journald/README.md) on Linux. The message and the attributes are a text line's (`msg key=value ...`),
public (not `<private>`); the level is the log's type — `debug` as debug, `info` as info, `warn` as the default type,
`error` and above as error — so the system keeps them as it keeps its own: debug and info in memory unless the subsystem
is configured otherwise, the rest on disk. The time, the process and the thread are the system's own fields. Elsewhere
than macOS, and in a library built by GCC, which lacks clang's builtin for the log's format, every record is dropped.

## Rules

- A handle of one word; the copies share the log, made once by `os_log_create` and kept for the process, as the
  system keeps it.
- Any thread may log through it.
- A handler takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<slog::os_log_handler>`, compared by identity.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](os_log_handler.md) | a handler of a subsystem and a category |
| [handle](handle.md) | writes a record into the log |
| [enabled](enabled.md) | checks whether the system keeps records of a level now |
| [subsystem](subsystem.md) | the subsystem |
| [category](category.md) | the category |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    slog::os_log_handler unified("com.example.backup", "upload");
    slog::logger log(unified, slog::level::debug);
    log.error("upload failed", "file", "photos.tar", "attempt", 3);
}
```

## See also

- [family::handler](../family/handler.md): the family it declares
- [journald](../journald/README.md), [syslog](../syslog/README.md): the other systems' logs
- [handler](../handler/README.md), [logger](../logger/README.md)
