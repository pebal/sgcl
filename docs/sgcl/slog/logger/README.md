[sgcl](../../README.md) › [slog](../README.md)

# sgcl::slog::logger

```cpp
#include <sgcl/slog/logger.h>   // or <sgcl/slog.h>

namespace sgcl::slog {
    class logger;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::slog::logger` is slog's `Logger`: what a record is written as — text or JSON on a [writer](../../io/writer/README.md),
or given to a [handler](../handler/README.md) of the program — from which level, with which attributes of its own. It is made
once, by its constructor, from [options](../options.md), from a writer and a level for text lines, or from a handler and
a level; nothing of it changes later but a [level_var](../level_var/README.md)'s level. The verbs —
[debug, info, warn, error and log](log.md) — write a record; [with](with.md) and
[group](group.md) give a new logger and leave the one they were called on as it was.

Against Go, the handler is chosen by the options rather than built and passed, and the pairs of a record are checked
by the compiler. The logger the free functions write through is the [default logger](../default_logger.md).

## Rules

- **Children.** `with` and `group` give a new logger: `base.with("k", 1)` is a child, `base` still writes without
  `k`.
- **The output is shared.** The copies of a logger and the loggers made from it by `with` and `group` share its
  output: the writer, its batches when buffered, the count of the records lost. Each constructor makes an output of
  its own.
- **Never empty.** A logger made by the default constructor writes text lines on `io::stderr` from `info` up, every
  method working; a logger moved from is the same logger (a move copies the word).
- **The default logger** is the module's own, kept in a [box](../../core/box/README.md).
- **From every thread.** The verbs may be called from any thread at once; a record is one write to the writer, or
  one call of the handler ([The rules](../README.md#the-rules)).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](logger.md) | constructs the logger from options, a writer or a handler |
| `(destructor)` | drops the word; the output lives while a copy or a child holds it |
| `operator=` | copies or moves the word of another logger; a move is a copy, as a `tracked_ptr`'s is: the logger moved from is the same logger still |

#### Children

| Function | Description |
|---|---|
| [with](with.md) | a logger that writes these attributes in every record |
| [group](group.md) | a logger whose later attributes are in a group |

#### Records

| Function | Description |
|---|---|
| [log, debug, info, warn, error](log.md) | writes a record of a level |

#### Observers

| Function | Description |
|---|---|
| [enabled](enabled.md) | checks whether a record of a level is written |
| [dropped](dropped.md) | the records whose write failed |

#### Output

| Function | Description |
|---|---|
| [flush](flush.md) | writes the batches of a buffered logger now |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    io::buffer out;
    slog::level_var least(slog::level::warn);
    slog::logger log(slog::options{.out = out, .level_var = least, .utc = true});

    log.info("not written");
    least.set(slog::level::debug);
    log.info("written", "attempt", 2);

    auto child = log.with("user", "ala").group("req");
    child.warn("slow", "path", "/users", "took", 250 * millisecond);
    log.info("the parent as it was");

    print(out.text());
    println("{} records lost, debug {}", log.dropped(), log.enabled(slog::level::debug));
}
```

Output:

```text
time=2026-09-28T12:05:01.123Z level=INFO msg=written attempt=2
time=2026-09-28T12:05:01.123Z level=WARN msg=slow user=ala req.path=/users req.took=250ms
time=2026-09-28T12:05:01.123Z level=INFO msg="the parent as it was"
0 records lost, debug true
```

## See also

- [options](../options.md): what a logger is made with
- [default_logger](../default_logger.md), [set_default](../set_default.md): the logger of the free functions
- [handler](../handler/README.md): the records given to the program
- `tests/slog/logger.cpp`, `tests/slog/oracle.cpp`: every behaviour of the logger, checked
- [sgcl::slog](../README.md)
