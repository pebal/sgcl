[sgcl](../../README.md) › [net](../README.md) › [connection](README.md)

# sgcl::net::connection::set_write_deadline

```cpp
void set_write_deadline(time_point t) const;
```

Sets the deadline of the writes to `t`, an absolute time on the module's [clock](../../core/clock/README.md): Go's
`Conn.SetWriteDeadline`. A write that starts after it, or would wait past it for room, fails with `ETIMEDOUT`
(`is_timeout()`); the reads are not touched. `time_point()` removes it. A change applies to the writes in progress.
A write that fails part way reports the error alone, and the connection is then of no use but to close. On a pair
in memory ([in_memory](in_memory.md)) the deadline is a timer while it is set, and none once the writes have ended
([close](close.md), [close_write](close_write.md)): the deadline is then kept as a time alone.

## How it works

On a socket the deadline of the writes is one timer of the scheduler's, armed when a write first waits past now (a
deadline nobody waits under costs no timer), and holding the connection weakly, so that a connection dropped without
[close](close.md) is collected before its deadline. A later deadline keeps the armed timer, which fires at its old
point, wakes nobody and arms a timer for the rest. An earlier one moves that timer to the new point in the timers' heap
at the next wait, O(log n) in the timers waiting, with no new timer and none left behind (only a timer caught as it
fires is replaced by a new one). So a loop that sets an earlier deadline before each write costs no timer a round.

## Parameters

| Parameter | Description |
|---|---|
| `t` | the deadline of the writes; `time_point()` for none |

## Return value

None.

## Complexity

Constant; the writes waiting are woken to look at the new deadline.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    auto [a, b] = net::connection::in_memory();
    a.set_write_deadline(clock::now() + 20ms);
    auto w = a.write("nobody reads it");  // a pair in memory waits for the reader
    println("{} {}", w.error().message(), w.error().is_timeout());
}
```

Output:

```text
write pipe: Operation timed out true
```

## See also

- [set_deadline](set_deadline.md): both directions
- [write_deadline](write_deadline.md): the deadline now
- [sgcl::net::connection](README.md)
