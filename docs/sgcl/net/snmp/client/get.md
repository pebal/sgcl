[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [client](README.md)

# sgcl::net::snmp::client::get, async_get

```cpp
expected<value, io::error> get(const oid& name) const;                                    // (1)
expected<vector<variable>, io::error> get(const vector<oid>& names) const;                // (2)
async::task<expected<value, io::error>> async_get(oid name) const;                        // (3)
async::task<expected<vector<variable>, io::error>> async_get(vector<oid> names) const;    // (4)
```

GET (RFC 3416 §4.2.1): the values of instance names in one request. A name the agent does not have is answered
with noSuchObject or noSuchInstance, a value, not an error.

1. The value of one name.
2. The bindings of several, in their order.
- (1–2) Wait on the calling thread; (3–4) the same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `name`, `names` | instance names: a scalar's `.0`, a table cell's column and index |

## Return value

The [value](../value/README.md) or the [variables](../variable.md), or the [io::error](../../../io/error/README.md):
the agent's error-status (category `"snmp"`, the binding it names in the path), USM's reports
(`errc::wrong_digest`, `errc::decryption_error`, `errc::unknown_user`, `errc::not_in_time_window` after one
resynchronisation), `ETIMEDOUT` when no answer came after the retries, `ECANCELED` for the stop or [close](close.md).

## Complexity

A round trip, more on loss.

## Exceptions

- (1–4) `std::logic_error` when the handle is empty (default-constructed); (3) and (4) throw it at the call, before
  a task is made.
- (1–2) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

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
    println("{}", c.get(net::snmp::oid("1.3.6.1.2.1.1.5.0"))->to_string());
    println("{}", c.get(net::snmp::oid("1.3.6.1.2.1.1.99.0"))->to_string());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    a.close();
    serving.wait();
}
```

Output:

```text
STRING: "router-7"
No Such Object available on this agent at this OID
```

## See also

- [walk, async_walk](walk.md)
- [client](README.md)
