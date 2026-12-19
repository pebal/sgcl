[sgcl](../../README.md) › [net](../README.md) › [tls_rpt](README.md)

# sgcl::net::tls_rpt::send, async_send

```cpp
expected<void, io::error> send(const report& r, const string& from, const send_options& o = {});
async::task<expected<void, io::error>> async_send(report r, string from, send_options o = {});
```

The report to every destination of its domain's [record](record/README.md) (`_smtp._tls.<domain>`, the domain of
its policies, [domain](report/domain.md)): to an `https:` one a POST of `application/tlsrpt+gzip`; to a `mailto:`
one the [mail form](report/to_email.md) from `from`, delivered by its MX and DKIM-signed with `o.smtp.dkim` (RFC
8460 §5.3). Every destination is tried, whatever an earlier one answered. An `https:` destination's redirect is
not followed, whatever the client of the options says: the URI is the record's, chosen by the domain reported on,
and a redirect to an address inside this network would make the report a request there; a 3xx is that
destination's refusal. Options whose `smtp.dkim` holds an empty handle (a default-constructed
[dkim::signer](../dkim/signer/README.md)) are the program's mistake, refused at the call before anything is looked up
or tried; with no signer at all (`smtp.dkim` none), a `mailto:` destination fails through the error as before.

`send` waits on the calling thread; a task awaits `async_send`.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the report |
| `from` | the sender's address of a mail report |
| `o` | the resolver, the HTTP client, the SMTP settings |

## Return value

Nothing when every destination took it; else the error of the first that did not: what [lookup](lookup.md) gives
for the record (`net::errc::no_data` for none), `EINVAL` for a report of no single domain or a `mailto:` without
a DKIM signer, `net::errc::http_status` for a status other than 2xx (a redirect among them), the refusal of the mail
(`net::errc::smtp_reply`), `net::errc::unsupported_scheme` for a URI of another scheme.

## Complexity

A TXT lookup, a request or a delivery per destination.

## Exceptions

- `send`, `async_send`: `std::invalid_argument` ("sgcl::net::tls_rpt::send: an empty dkim signer") when `o.smtp.dkim`
  holds an empty handle, at the call: `async_send`'s before its task is made.
- `send`: `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    net::tls_rpt::report r;
    r.organization = "Example Sender";
    net::tls_rpt::report::policy p;
    p.domain = "example.com";
    r.policies.push_back(p);
    auto sent = net::tls_rpt::send(r, "tlsrpt@sender.example");
    println("{}", sent ? string("sent") : sent.error().message());
}
```

Sample output:

```text
tls-rpt _smtp._tls.example.com: no DNS record of the type asked
```

## See also

- [send_options](send_options.md), [recorder::take](recorder/take.md)
- [tls_rpt](README.md)
