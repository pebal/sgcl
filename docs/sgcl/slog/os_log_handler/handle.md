[sgcl](../../README.md) › [slog](../README.md) › [os_log_handler](README.md)

# sgcl::slog::os_log_handler::handle

```cpp
void handle(const record& r) const;
```

Writes a record into the log, of the type of its level, when the system keeps that type now: the message and the
attributes as a text line's, one `os_log` call, read with the list the record carries: a container or a document in a
value with a key on the logger's [options](../options.md)`::redact` is written with `[REDACTED]` under it. What a
[logger](../logger/README.md) made of the handler calls; a program calls it itself only to hand a record on.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the [record](../record/README.md) |

## Return value

None.

## Complexity

Linear in the record's text.

## Exceptions

What a value's `to_text` throws while the line is made.

## Example

```cpp
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    slog::os_log_handler unified("com.example.app");
    slog::memory kept;
    slog::logger(kept).warn("low battery", "percent", 5);
    for (const slog::record& r : kept.records()) {
        unified.handle(r);
    }
}
```

## See also

- [enabled](enabled.md)
- [sgcl::slog::os_log_handler](README.md)
