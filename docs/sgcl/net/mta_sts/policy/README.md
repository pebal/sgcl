[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md)

# sgcl::net::mta_sts::policy

```cpp
#include <sgcl/net/mta_sts.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::mta_sts {
    struct policy;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::mta_sts::policy` is an MTA-STS policy (RFC 8461 §3.2): what a sender must do ([mode](../mode.md)), the
patterns of the exchangers it may deliver to, and how long it keeps the policy; with what a [lookup](../lookup.md)
knows of it — the domain, the id of the record it was fetched under, when. A plain value: [parse](parse.md) reads
the file, [to_string](to_string.md) writes it to publish, [matches](matches.md) tells an exchanger the policy
names.

## Member objects

| Member | Description |
|---|---|
| `mode` | the [mode](../mode.md); `none` by default |
| `mx` | the patterns: a name (`"mx1.example.com"`) or `"*."` and a name (`"*.mail.example.com"`, one label in place of the `*`) |
| `max_age` | how long a sender keeps the policy, whole seconds, at most 31557600 (a year) |
| `domain` | the policy domain; a lookup's, empty from parse |
| `id` | the record's id the policy was fetched under; a lookup's |
| `fetched` | when it was fetched; none from parse (such a policy never [expires](expired.md)) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](policy.md) | an empty policy, or one of a literal's text |
| [parse](parse.md) | a policy of a file's text |
| [to_string](to_string.md) | the file's text |
| [matches](matches.md) | whether a pattern names an exchanger |
| [expired](expired.md) | whether its `max_age` has passed since it was fetched |
| [operator==](operator_cmp.md) | whether two policies are the same in every member |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::mta_sts::policy p;
    p.mode = net::mta_sts::mode::enforce;
    p.mx.push_back("mx1.example.com");
    p.mx.push_back("*.mail.example.com");
    p.max_age = 7 * 24 * hour;
    print("{}", p.to_string().replace("\r\n", "\n"));
    println("{} {}", p.matches("mx2.mail.example.com"), p.matches("mail.example.com"));
}
```

Output:

```text
version: STSv1
mode: enforce
mx: mx1.example.com
mx: *.mail.example.com
max_age: 604800
true false
```

## See also

- [record](../record/README.md), [cache](../cache/README.md)
- [serve](../serve.md)
- [mta_sts](../README.md)
