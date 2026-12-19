[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md)

# sgcl::net::mta_sts::record

```cpp
#include <sgcl/net/mta_sts.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::mta_sts {
    struct record;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::mta_sts::record` is the TXT record a domain publishes at `_mta-sts.<domain>` (RFC 8461 §3.1): the
version and the id of the policy published. The id changes whenever the policy does, and a sender that sees a new
id fetches the policy again. A plain value: [parse](parse.md) reads one, [to_string](to_string.md) writes one to
publish.

## Member objects

| Member | Description |
|---|---|
| `id` | the policy's id, 1 to 32 letters and digits (`"20260901T000000"`) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](record.md) | an empty record, or one of a literal's text |
| [parse](parse.md) | a record of a TXT record's text |
| [to_string](to_string.md) | the record's text |
| [operator==](operator_cmp.md) | whether two records name the same id |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::mta_sts::record r;
    r.id = "20260901T000000";
    println("_mta-sts.example.com. IN TXT \"{}\"", r.to_string());
}
```

Output:

```text
_mta-sts.example.com. IN TXT "v=STSv1; id=20260901T000000;"
```

## See also

- [policy](../policy/README.md)
- [lookup](../lookup.md)
- [mta_sts](../README.md)
