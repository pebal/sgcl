[sgcl](../../README.md) › [net](../README.md) › [mta_sts](README.md)

# sgcl::net::mta_sts::mode

```cpp
#include <sgcl/net/mta_sts.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::mta_sts {
    enum class mode : uint8_t { none, testing, enforce };
}
```

What a [policy](policy/README.md) asks of a sender (RFC 8461 §5); [to_string](to_string.md) writes it as the policy
file does.

| Value | Description |
|---|---|
| `none` | nothing: the domain withdraws its policy, a sender forgets the one it kept |
| `testing` | mail goes as without a policy; the failures are reported ([tls_rpt](../tls_rpt/README.md)) |
| `enforce` | mail goes only to an exchanger a pattern matches, only over verified TLS |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    string text = "version: STSv1\nmode: testing\nmx: mx.example.com\nmax_age: 86400\n";
    auto p = net::mta_sts::policy::parse(text);
    println("{}", p->mode == net::mta_sts::mode::testing);
}
```

Output:

```text
true
```

## See also

- [policy](policy/README.md)
- [to_string](to_string.md)
- [mta_sts](README.md)
