[sgcl](../../README.md) › [net](../README.md) › [tls_rpt](README.md)

# sgcl::net::tls_rpt::to_string

```cpp
string to_string(policy_type t) noexcept;    // (1)
string to_string(result_type t) noexcept;    // (2)
```

1. A policy type as a report writes it: `"sts"`, `"tlsa"`, `"no-policy-found"`.
2. A result type as the registry names it: `"starttls-not-supported"`, `"certificate-expired"`, ...

## Parameters

| Parameter | Description |
|---|---|
| `t` | the type |

## Return value

Its name.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    println("{}", net::tls_rpt::to_string(net::tls_rpt::policy_type::sts));
    println("{}", net::tls_rpt::to_string(net::tls_rpt::result_type::sts_webpki_invalid));
}
```

Output:

```text
sts
sts-webpki-invalid
```

## See also

- [policy_type](policy_type.md), [result_type](result_type.md)
- [tls_rpt](README.md)
