[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [recorder](README.md)

# sgcl::net::tls_rpt::recorder::add

```cpp
void add(const session& s) const;
```

A session counted under its policy — its domain, type, lines and patterns: another session of the same counts
with it, one of another policy starts a policy of its own. The domain is compared without case and without its
trailing dots: `Example.COM`, `example.com` and `example.com.` are one policy, reported as `example.com`. Without a failure it is a success; with one, a failure
of the group of the same result type, addresses, exchanger, greeting's name and reason.

The policies and the groups of failures together are the recorder's entries, at most its options' `max_entries` of
them and `max_bytes` of what they hold ([options](../recorder-options.md)). A session of a policy not kept yet whose
entry would pass either bound is dropped, and so are the details of a failure not kept yet, its policy's `failed`
still counted; each is counted by [dropped](dropped.md). Every session is counted by
[size](size.md), a dropped one too.

## Parameters

| Parameter | Description |
|---|---|
| `s` | the [session](../session/README.md) |

## Return value

None.

## Complexity

Linear in the session's strings, which are hashed (the policy's before the recorder's lock is taken, a failure's
details under it) and compared; besides, constant on average, whatever the number of entries: a lookup in the index
of the policies and one in that of the failures, and the compares of one chain each
([How it works](README.md#how-it-works)). A new entry copies the session's strings and sums their bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::recorder rec;
    net::tls_rpt::session s;
    s.domain = "example.com";
    s.receiving_mx_hostname = "mx1.example.com";
    s.failure = net::tls_rpt::result_type::starttls_not_supported;
    rec.add(s);
    rec.add(s);
    auto r = rec.take("Example Sender", "tlsrpt@sender.example");
    auto& failures = r[0].policies[0].failures;
    println("{} {}", failures.size(), failures[0].failed_session_count);
}
```

Output:

```text
1 2
```

## See also

- [take](take.md)
- [recorder](README.md)
