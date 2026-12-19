[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [session](README.md)

# sgcl::net::tls_rpt::session::of

```cpp
static session of(const mta_sts::policy& p);
```

A session under an MTA-STS [policy](../../mta_sts/policy/README.md): its domain, the type `sts`, the policy's file
line by line as the policy strings, its patterns as the `mx_hosts`; the rest left for the session's outcome.

## Parameters

| Parameter | Description |
|---|---|
| `p` | the policy applied |

## Return value

The session.

## Complexity

Linear in the policy.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::mta_sts::policy p("version: STSv1\nmode: testing\nmx: *.example.com\nmax_age: 86400\n");
    p.domain = "example.com";
    auto s = net::tls_rpt::session::of(p);
    println("{} {}", s.domain, net::tls_rpt::to_string(s.type));
    for (auto& line : s.policy_strings) {
        println("{}", line);
    }
}
```

Output:

```text
example.com sts
version: STSv1
mode: testing
mx: *.example.com
max_age: 86400
```

## See also

- [session](README.md)
