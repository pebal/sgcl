[sgcl](../../README.md) › [net](../README.md) › [tls_rpt](README.md)

# sgcl::net::tls_rpt::result_type

```cpp
#include <sgcl/net/tls_rpt.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::tls_rpt {
    enum class result_type : uint8_t {
        starttls_not_supported, certificate_host_mismatch, certificate_expired,
        certificate_not_trusted, validation_failure, tlsa_invalid, dnssec_invalid, dane_required,
        sts_policy_fetch_error, sts_policy_invalid, sts_webpki_invalid
    };
}
```

Why a session failed (RFC 8460 §4.3); [to_string](to_string.md) writes the registry's name. A
[report::failure](report-failure.md) holds the name as text, so that a report of a name registered later still
reads.

| Value | Description |
|---|---|
| `starttls_not_supported` | the exchanger offered no STARTTLS |
| `certificate_host_mismatch` | its certificate is not of its name |
| `certificate_expired` | its certificate has expired, or is not yet valid |
| `certificate_not_trusted` | its certificate leads to no trusted root |
| `validation_failure` | any other failure of TLS, or an exchanger the MTA-STS policy does not name |
| `tlsa_invalid` | DANE: a TLSA record that does not validate |
| `dnssec_invalid` | DANE: DNSSEC failed |
| `dane_required` | DANE: no TLSA record where one is required |
| `sts_policy_fetch_error` | MTA-STS: the policy could not be fetched |
| `sts_policy_invalid` | MTA-STS: the record or the policy does not parse |
| `sts_webpki_invalid` | MTA-STS: the policy host's certificate does not verify |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::session s;
    s.failure = net::tls_rpt::result_type::certificate_expired;
    println("{}", net::tls_rpt::to_string(*s.failure));
}
```

Output:

```text
certificate-expired
```

## See also

- [session](session/README.md), [report::failure](report-failure.md)
- [tls_rpt](README.md)
