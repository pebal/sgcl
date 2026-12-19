[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [cache](README.md)

# sgcl::net::mta_sts::cache::get, async_get

```cpp
expected<optional<policy>, io::error> get(const string& domain, const options& o = {}) const;
async::task<expected<optional<policy>, io::error>> async_get(string domain, options o = {}) const noexcept;
```

The policy that applies to mail for the domain now, as RFC 8461 §5.1 decides it: the domain's record asked of DNS;
when its id is the id of the policy kept, that policy; else the policy fetched, kept and given. A lookup of the
record or a fetch that fails falls back to the policy kept while it has not expired; with none kept the domain has
no policy. A policy of mode `none` is given as it is: the caller treats it as none.

`get` waits on the calling thread; a task awaits `async_get`.

## Parameters

| Parameter | Description |
|---|---|
| `domain` | the recipients' domain |
| `o` | the resolver of the record, the HTTP client of the fetch, its wait |

## Return value

The policy, or `nullopt` when the domain has none; `net::errc::invalid_address` for a domain that is no name.

## Complexity

A TXT lookup; an HTTPS fetch when the id changed or nothing is kept.

## Exceptions

- `get`: `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- `async_get`: none.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::mta_sts::cache c;
    auto p = c.get("gmail.com");
    if (p && *p) {
        println("{} {}", net::mta_sts::to_string((*p)->mode), (*p)->mx.size());
    }
    println("{}", c.size());
}
```

Sample output:

```text
enforce 5
1
```

## See also

- [find](find.md), [lookup](../lookup.md)
- [cache](README.md)
