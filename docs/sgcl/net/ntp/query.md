[sgcl](../../README.md) › [net](../README.md) › [ntp](README.md)

# sgcl::net::ntp::query, async_query

```cpp
expected<response, io::error> query(const string& server = string("pool.ntp.org"),                // (1)
                                    const options& o = {});
async::task<expected<response, io::error>> async_query(string server = string("pool.ntp.org"),    // (2)
                                                       options o = {}) noexcept;
```

One query of the server: a client's packet of NTPv4 sent over UDP, the server's answer read and checked, and what
it says of this machine's clock — [response](response.md)'s offset, the server's clock less this one's, and delay,
the round trip less the server's own time. The answer is waited for at most the [options](options.md)' timeout.

With [options](options.md)`::nts`, Network Time Security (RFC 8915): `server` is the key exchange's
`"host[:4460]"`, a TLS 1.3 key exchange is made first, and the query is authenticated with the keys and a cookie it
gave; an answer that does not authenticate is dropped and waited past. The call keeps nothing: every call makes a
key exchange, so a program that asks again and again holds a [client](client/README.md), which keeps the keys and
the cookies and spaces its key exchanges as RFC 8915 §4.2 asks.

`query` waits on the calling thread; a task awaits `async_query`.

## Parameters

| Parameter | Description |
|---|---|
| `server` | "host[:123]"; with `o.nts`, "host[:4460]" |
| `o` | the timeout, the stop, NTS and its TLS settings |

## Return value

The server's answer; `errc::kiss_of_death` (the code in the path), `errc::unsynchronized`, `errc::malformed`,
`ETIMEDOUT`, `ECANCELED`, the resolver's error for a name that is not there; with NTS `errc::nts_key_exchange`,
`errc::nts_refused` and the TLS error of a key exchange that did not authenticate the server ([errc](errc.md)).

## Complexity

A round trip; with NTS, a key exchange (a TCP connection and a TLS 1.3 handshake) before it.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ntp.h>

using namespace sgcl;

int main() {
    net::ntp::response r = net::ntp::query("pool.ntp.org").value();
    bool close_enough = r.offset.milliseconds() < 1000 && r.offset.milliseconds() > -1000;
    println("stratum {}, off by less than a second: {}", r.stratum, close_enough);
}
```

Output:

```text
stratum 2, off by less than a second: true
```

## See also

- [response](response.md)
- [options](options.md)
- [client](client/README.md): many queries of one server, NTS's keys and cookies kept
- [ntp](README.md)
