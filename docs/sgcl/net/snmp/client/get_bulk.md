[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [client](README.md)

# sgcl::net::snmp::client::get_bulk, async_get_bulk

```cpp
expected<vector<variable>, io::error> get_bulk(const vector<oid>& names, int non_repeaters,      // (1)
                                               int max_repetitions) const;
async::task<expected<vector<variable>, io::error>> async_get_bulk(vector<oid> names,             // (2)
                                                                  int non_repeaters,
                                                                  int max_repetitions) const;
```

GETBULK (RFC 3416 §4.2.3): the first `non_repeaters` names stepped once, as GETNEXT does, the others up to
`max_repetitions` times each, in one request. The agent may answer fewer to fit its message size.

1. Waits on the calling thread.
2. The same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `names` | the names to step from |
| `non_repeaters` | how many of the first names are stepped once |
| `max_repetitions` | how many steps for each of the others |

## Return value

The bindings, the non-repeaters' first, then the repetitions name by name, or the
[io::error](../../../io/error/README.md): the agent's error-status (category `"snmp"`, the binding it names in the path), USM's reports
(`errc::wrong_digest`, `errc::decryption_error`, `errc::unknown_user`, `errc::not_in_time_window` after one
resynchronisation), `ETIMEDOUT` when no answer came after the retries, `ECANCELED` for the stop or [close](close.md).

## Complexity

A round trip, more on loss.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::snmp::user ops = {.name = "ops",
                           .auth = net::snmp::auth::sha256,
                           .auth_password = "authpass123",
                           .privacy = net::snmp::privacy::aes128,
                           .privacy_password = "privpass123"};
    net::snmp::agent a;
    a.users = {ops};
    a.set(net::snmp::oid("1.3.6.1.2.1.1.5.0"), net::snmp::value::text("router-7"));
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    auto serving = async::spawn(a.async_serve(u));
    string at = u.local_endpoint().to_string();
    net::snmp::client c = net::snmp::client::connect(at, {.user = ops}).value();
    auto rows = c.get_bulk({net::snmp::oid("1.3.6.1.2.1.1")}, 0, 3).value();
    for (auto& v : rows) {
        println("{}", v.name);
    }
    if (auto done = c.close(); !done) println("{}", done.error().message());
    a.close();
    serving.wait();
}
```

Output:

```text
1.3.6.1.2.1.1.1.0
1.3.6.1.2.1.1.2.0
1.3.6.1.2.1.1.3.0
```

## See also

- [walk, async_walk](walk.md)
- [client](README.md)
