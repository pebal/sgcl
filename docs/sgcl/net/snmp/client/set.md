[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [client](README.md)

# sgcl::net::snmp::client::set, async_set

```cpp
expected<vector<variable>, io::error> set(const vector<variable>& values) const;                // (1)
async::task<expected<vector<variable>, io::error>> async_set(vector<variable> values) const;    // (2)
```

SET (RFC 3416 §4.2.5) of the bindings in one request: the agent takes all of them or none. SNMPv3 only.

1. Waits on the calling thread.
2. The same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `values` | the names and their new values |

## Return value

The agent's answer bindings, or the [io::error](../../../io/error/README.md): `errc::v2c_read_only` over SNMPv2c
(nothing sent), `errc::not_writable`, `errc::no_access`, `errc::wrong_type` and the other error-status of the agent
with the binding in the path, the agent's error-status (category `"snmp"`, the binding it names in the path), USM's reports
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
    net::snmp::variable location = {net::snmp::oid("1.3.6.1.2.1.1.6.0"),
                                    net::snmp::value::text("rack 4")};
    auto refused = c.set({location});  // no authorize: every user reads, nobody writes
    println("{}", refused.error().code().message());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    a.close();
    serving.wait();
}
```

Output:

```text
noAccess: the user may not reach the name
```

## See also

- [agent::handle](../agent/handle.md): a writable subtree
- [client](README.md)
