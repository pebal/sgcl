[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [client](README.md)

# sgcl::net::snmp::client::walk, async_walk

```cpp
expected<vector<variable>, io::error> walk(const oid& root) const;                                  // (1)
expected<void, io::error> walk(const oid& root, const function<bool(const variable&)>& f) const;    // (2)
async::task<expected<vector<variable>, io::error>> async_walk(oid root) const;                      // (3)
async::task<expected<void, io::error>> async_walk(oid root,                                         // (4)
                                                  function<bool(const variable&)> f) const;
```

Every variable under `root`, in the agent's order, by GETBULK repeated (`options::max_repetitions` a request), what
`snmpwalk` and `snmpbulkwalk` do: ended by a name outside the root or endOfMibView. The root itself when it is an
instance with nothing under it.

1. The variables, in a vector.
2. Each given to `f` as it comes, for tables too large to hold; `f` returns false to stop.
- (1–2) Wait on the calling thread; (3–4) the same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `root` | the subtree |
| `f` | given each variable; false stops the walk |

## Return value

The variables, or nothing for (2, 4), or the [io::error](../../../io/error/README.md): `errc::not_increasing` when the
agent answers a name not after the one asked (a loop), the agent's error-status (category `"snmp"`, the binding it names in the path), USM's reports
(`errc::wrong_digest`, `errc::decryption_error`, `errc::unknown_user`, `errc::not_in_time_window` after one
resynchronisation), `ETIMEDOUT` when no answer came after the retries, `ECANCELED` for the stop or [close](close.md).

## Complexity

A round trip per `max_repetitions` variables.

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
    int n = 0;
    c.walk(net::snmp::oid("1.3.6.1.2.1.1"), [&n](const net::snmp::variable& v) {
        println("{}", v.name);
        return ++n < 2;
    });
    if (auto done = c.close(); !done) println("{}", done.error().message());
    a.close();
    serving.wait();
}
```

Output:

```text
1.3.6.1.2.1.1.1.0
1.3.6.1.2.1.1.2.0
```

## See also

- [get_bulk, async_get_bulk](get_bulk.md)
- [options](../options.md): `max_repetitions`
- [client](README.md)
