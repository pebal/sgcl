[sgcl](../../README.md) › [net](../README.md) › tls_rpt

# sgcl::net::tls_rpt

```cpp
#include <sgcl/net/tls_rpt.h>   // namespace sgcl::net::tls_rpt; or <sgcl/net/smtp.h>
```

SMTP TLS Reporting (RFC 8460): what a sender of mail tells a receiving domain of the TLS sessions it made with the
domain's exchangers — how many succeeded under each policy ([MTA-STS](../mta_sts/README.md), DANE, none), which
failed and why — as a JSON [report](report/README.md) sent once a day to the addresses the domain publishes in its
[record](record/README.md) at `_smtp._tls.<domain>`. A domain that turns on MTA-STS in `testing` mode reads these
reports before it enforces. Go has no TLS-RPT in its standard library nor in `golang.org/x`.

Both sides are here. A sender counts its sessions in a [recorder](recorder/README.md) —
[smtp::deliver](../smtp/deliver.md) records its own when its [options](../smtp/options.md) name one — takes the
day's reports from it and [sends](send.md) each where its domain asks: by HTTPS POST or by mail. A receiving domain
reads a report from a message ([report::from_email](report/from_email.md)) or takes POSTs with the handler of
[receive](receive.md).

## The rules

1. A report covers one policy domain; its policies are those the sender applied to the domain's exchangers, each
   with its counts of sessions and its failures grouped by what failed where.
2. The failure types are the registry's names ([result_type](result_type.md)); a report read keeps a name it does
   not know as it came.
3. Mail reports go DKIM-signed (RFC 8460 §5.3): [send](send.md) refuses a `mailto:` destination without a signer.
4. The record is asked of DNS through the module's own resolver ([dns::options](../dns-options.md)), never of the
   link by multicast DNS: a domain under `.local` has no record. Its destinations are reached as any address is: a
   `mailto:` one by its MX, an `https:` one by the [http::client](../http/client/README.md) of
   [send_options](send_options.md), with no redirect followed.

## Functions

| Function | Header | Description |
|---|---|---|
| [lookup, async_lookup](lookup.md) | `tls_rpt/report.h` | a domain's record at `_smtp._tls.<domain>` |
| [receive](receive.md) | `tls_rpt/report.h` | an HTTP handler taking reports by POST |
| [send, async_send](send.md) | `tls_rpt/send.h` | a report to every destination of its domain's record |
| [to_string](to_string.md) | `tls_rpt/report.h` | a policy type or a result type as a report writes it |

## Classes

| Class | Header | Description |
|---|---|---|
| [record](record/README.md) | `tls_rpt/report.h` | the TXT record at `_smtp._tls.<domain>`: where reports go |
| [recorder](recorder/README.md) | `tls_rpt/report.h` | what a sender counts of its sessions between two reports |
| [recorder::options](recorder-options.md) | `tls_rpt/report.h` | the bound of what a recorder keeps |
| [report](report/README.md) | `tls_rpt/report.h` | a report: who, the period, the policies and their sessions |
| [report::failure](report-failure.md) | `tls_rpt/report.h` | a group of failed sessions of a policy |
| [report::policy](report-policy.md) | `tls_rpt/report.h` | a policy of a report and its sessions |
| [send_options](send_options.md) | `tls_rpt/send.h` | how a report is sent: the resolver, the HTTP client, the SMTP settings |
| [session](session/README.md) | `tls_rpt/report.h` | one TLS session of a sender, as a recorder counts it |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [policy_type](policy_type.md) | `tls_rpt/report.h` | `sts`, `tlsa`, `no_policy_found` |
| [result_type](result_type.md) | `tls_rpt/report.h` | why a session failed |

## See also

- [mta_sts](../mta_sts/README.md)
- [smtp::deliver](../smtp/deliver.md), [smtp::options](../smtp/options.md)
- RFC 8460; `tests/net/mail/tls_rpt.cpp`
