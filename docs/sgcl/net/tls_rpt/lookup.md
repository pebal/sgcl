[sgcl](../../README.md) › [net](../README.md) › [tls_rpt](README.md)

# sgcl::net::tls_rpt::lookup, async_lookup

```cpp
expected<record, io::error> lookup(const string& domain, const net::dns::options& o = {});
async::task<expected<record, io::error>> async_lookup(string domain, net::dns::options o = {}) noexcept;
```

The [record](record/README.md) of a domain at `_smtp._tls.<domain>`: the one TXT record that starts with
`v=TLSRPTv1`; none, or more than one, is no record (RFC 8460 §3). The record of a name under `.local` is not asked
of the link by multicast DNS: it is no record.

`lookup` waits on the calling thread; a task awaits `async_lookup`.

## Parameters

| Parameter | Description |
|---|---|
| `domain` | the policy domain |
| `o` | the resolver ([dns::options](../dns-options.md)); its servers empty, `/etc/resolv.conf`'s |

## Return value

The record; `net::errc::no_data` when there is none (or more than one), `net::errc::malformed_tls_report` for one
that does not [parse](record/parse.md), `net::errc::invalid_address` for a domain that is no name; DNS's errors.

## Complexity

One TXT lookup.

## Exceptions

- `lookup`: `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- `async_lookup`: none.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto r = net::tls_rpt::lookup("gmail.com");
    println("{}", r ? r->to_string() : r.error().message());
}
```

Sample output:

```text
v=TLSRPTv1; rua=mailto:sts-reports@google.com
```

## See also

- [send](send.md)
- [tls_rpt](README.md)
