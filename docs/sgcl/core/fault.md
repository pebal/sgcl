[sgcl](../README.md) › [core](README.md)

# sgcl::fault

```cpp
#include <sgcl/core/buggify.h>

namespace sgcl {
    enum class fault : uint32_t {
        none = 0,
        short_io = 1u << 0, io_error = 1u << 1, no_space = 1u << 2, too_many_files = 1u << 3,
        slow_io = 1u << 4, delayed_wake = 1u << 5, late_timer = 1u << 6, pool_saturated = 1u << 7,
        connection_reset = 1u << 8, connect_error = 1u << 9, timeout = 1u << 10,
        accept_error = 1u << 11, dns_failure = 1u << 12, stale_connection = 1u << 13,
        server_close = 1u << 14, flow_control = 1u << 15,
        small_buffers = 1u << 16,
        user = 1u << 31,
        all = 0xFFFFFFFFu
    };

    constexpr fault operator|(fault a, fault b) noexcept;
    constexpr bool operator&(fault a, fault b) noexcept;   // whether a class is shared
    constexpr fault operator~(fault a) noexcept;           // every class but a's
}
```

The classes of faults a simulation ([sgcl::sim](../sim/README.md)) may inject at a [buggify](buggify.md) point: what
a run lets fire at all ([options](../sim/options.md)`::faults`, a machine's
[set_faults](../sim/machine/set_faults.md)), a set combined with `|`. Every one is a failure the real system can
produce; none fires early (a timeout before its point would be a broken library, not a fault).

| Value | Description |
|---|---|
| `none` | no class |
| `short_io` | a read or write moves fewer bytes than asked and than it could: a segment's boundary, a signal |
| `io_error` | `EIO` from a device: a read, a write, a sync |
| `no_space` | `ENOSPC` |
| `too_many_files` | `EMFILE` from an open |
| `slow_io` | a device operation takes `slow_latency` |
| `delayed_wake` | a task made ready runs up to 5 ms later (a busy worker) |
| `late_timer` | a timer fires up to 10 ms after its point (once a firing: never held back again) |
| `pool_saturated` | a blocking job starts 1 to 100 ms later |
| `connection_reset` | `ECONNRESET` on a live connection, both ends |
| `connect_error` | a connect refused, or timed out at its timeout, though the listener is there |
| `timeout` | a segment held back past the reader's deadline (no library point places it yet) |
| `accept_error` | `ECONNABORTED` from an accept (never twice in a row: the next accept waits for a connection) |
| `dns_failure` | SERVFAIL for a name that exists |
| `stale_connection` | a pooled connection closed by its peer as it is taken (no library point yet) |
| `server_close` | a server ends a keep-alive connection after a response (no library point yet) |
| `flow_control` | an HTTP/2 window update held back (no library point yet) |
| `small_buffers` | the knobs at their smallest: a buffered reader filled 1 to 7 bytes at a time |
| `user` | the program's own points |
| `all` | every class |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/buggify.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    fault quiet_disk = ~(fault::io_error | fault::no_space);
    println("{} {}", quiet_disk & fault::io_error, quiet_disk & fault::short_io);
}
```

Output:

```text
false true
```

## See also

- [buggify](buggify.md), [buggify_value](buggify_value.md)
- [sgcl::sim](../sim/README.md)
