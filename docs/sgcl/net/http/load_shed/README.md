[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::load_shed

```cpp
#include <sgcl/net/http/load_shed.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class load_shed;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

Load shedding by queue delay, a [middleware](../middleware.md) with CoDel's control law (RFC 8289): when a server's
requests wait too long before their handlers run, the excess is answered at once with 503 Service Unavailable — a
[problem](../problem/README.md) detail with `Retry-After` — instead of being served late, so that the requests the
server keeps are served in time. A limit of concurrent requests or a rate limit needs a number chosen for each machine;
the queue delay needs none, and a short burst that the server absorbs within an interval sheds nothing. Go's standard
library has none.

## Rules

- A request's [priority](../priority.md) is the options' function's: `critical` is never shed, `normal` by CoDel's law,
  `low` whenever its delay is above the target, before the normal ones go.
- The middleware belongs first in the `use` list: a request shed before the others run costs the least.
- A shed request is answered 503 with `Retry-After` (the options' seconds) and a problem detail, and counted
  ([shed](shed.md)); the handler does not run.
- A handle of one word: copies share the state, so one value used on several routes sheds them together, and are equal
  ([operator==](operator_cmp.md)), two made apart are not; it takes part in the atomics by its word
  ([atomic](../../../core/atomic-handle/README.md)).

## How it works

A request's queue delay is the time from when the server began to read its head
([request::received_at](../request/received_at.md)) to the middleware, or the delay a probe of the scheduler's queue
measured last, whichever is greater. The probe is needed because a request of HTTP/1.1 is served in its connection's
task: its own wait on the scheduler is spent before its bytes are read, and the time since its head would be about 0
however loaded the workers are. A probe is a task spawned at most every `interval / 8` while requests come, which
measures how long it waited from its spawn to its run; one still waiting counts as at least its age, and a measured
delay is used for one interval.

The decision is RFC 8289 §5's: the delay at or above the target since a first time plus an interval enters the dropping
state, in which a normal request is shed when the next drop is due, the drops spaced `interval / sqrt(count)` apart; the
state is left at the first request whose delay is below the target, and entered again within 16 intervals with the count
of its last cycle (the Linux variant). The point it may be entered at is the first time plus the interval, one add that
saturates at the end of the clock's count of nanoseconds (an int64, about 292 years from its origin): an interval of
`duration::max()` never enters it, and only `low` requests are shed. The state is three atomic words changed by
compare-and-swap: no lock. A decision costs one clock read and a few atomic operations; a `critical` request costs no
clock read.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](load_shed.md) | the middleware of a target, an interval and a priority |
| [shed](shed.md) | the requests shed so far |
| [wrap](wrap.md) | the middleware around one handler |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same state |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::load_shed shedder;
    net::http::server srv;
    srv.use(shedder);
    srv.route("GET /", [](net::http::request, net::http::response_writer w) { w.write("served"); });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    println("{} {}, shed {}", rec.status(), rec.body(), shedder.shed());
}
```

Output:

```text
200 served, shed 0
```

## See also

- [load_shed_options](../load_shed_options.md)
- [priority](../priority.md)
- [rate_limit](../rate_limit/README.md): a rate per client
- [middleware](../middleware.md)
- [sgcl::net::http](../README.md)
