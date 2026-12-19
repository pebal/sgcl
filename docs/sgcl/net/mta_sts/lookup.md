[sgcl](../../README.md) › [net](../README.md) › [mta_sts](README.md)

# sgcl::net::mta_sts::lookup, async_lookup

```cpp
expected<policy, io::error> lookup(const string& domain, const options& o = {});
async::task<expected<policy, io::error>> async_lookup(string domain, options o = {}) noexcept;
```

The policy of a domain as published now, with no cache: its TXT record at `_mta-sts.<domain>` (exactly one that
starts with `v=STSv1`; none, or more than one, is no policy), then the file at
`https://mta-sts.<domain>/.well-known/mta-sts.txt` — status 200, `text/plain`, at most 64 KB, no redirect
followed (RFC 8461 §3.3). The policy's `domain`, `id` (the record's) and `fetched` are filled. The record of a name
under `.local` is not asked of the link by multicast DNS: it is no record.

What a sender applies is [cache::get](cache/get.md)'s decision, which also falls back to the policy kept; `lookup`
is for tools, monitoring and a domain's own checks of what it publishes.

`lookup` waits on the calling thread; a task awaits `async_lookup`.

## Parameters

| Parameter | Description |
|---|---|
| `domain` | the policy domain |
| `o` | the resolver, the HTTP client, the fetch's wait |

## Return value

The policy; `net::errc::no_data` for no record (or more than one), `net::errc::malformed_mta_sts` for a record or a
file that does not parse or a file not served as `text/plain`, `net::errc::http_status` for a status other than
200 (a redirect among them), `net::errc::body_too_large` past 64 KB, `net::errc::invalid_address` for a domain that
is no name; the errors of the fetch's connection and of its TLS (a certificate not valid for `mta-sts.<domain>`).

## Complexity

A TXT lookup and an HTTPS request.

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
    auto p = net::mta_sts::lookup("gmail.com");
    if (!p) {
        println("{}", p.error().message());
        return 1;
    }
    println("{} {} {}", p->id, net::mta_sts::to_string(p->mode), p->max_age.milliseconds() / 1000);
    for (auto& m : p->mx) {
        println("mx: {}", m);
    }
}
```

Sample output:

```text
20190429T010101 enforce 86400
mx: gmail-smtp-in.l.google.com
mx: *.gmail-smtp-in.l.google.com
```

## See also

- [cache::get](cache/get.md), [options](options.md)
- [mta_sts](README.md)
