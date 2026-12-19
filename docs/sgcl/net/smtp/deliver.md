[sgcl](../../README.md) › [net](../README.md) › [smtp](README.md)

# sgcl::net::smtp::deliver, async_deliver

```cpp
expected<receipt, io::error> deliver(const encoding::email& m, const options& o = {});         // (1)
async::task<expected<receipt, io::error>> async_deliver(encoding::email m, options o = {});    // (2)
```

The message to its recipients' own servers, without a server of one's own between: the recipients grouped by
domain, each domain's MX records looked up ([dns::lookup_mx](../dns/lookup_mx.md), the domain as a full name),
its exchangers tried in order of preference on port 25 (`o.port` when set), the next on a failure to connect or a
temporary refusal; the domain itself when it has no MX record (RFC 5321 §5.1), none for a null MX (RFC 7505).
STARTTLS when offered. Without a policy to enforce, TLS between mail servers is opportunistic and unauthenticated
(RFC 7435, as Postfix and the other MTAs have it): the exchanger's certificate is not checked during the handshake,
so a self-signed or mismatched one does not stop the delivery; it is checked after it, against `o.tls`'s roots and
`o.tls.server_name` (when empty, the exchanger's name, an IP address by its bytes), for TLS-RPT (unless
`o.tls.insecure_skip_verify` asks for no check), and such a session is never kept in `o.tls`'s session cache. No
session carries the credentials of `o`, under a policy or without one: an exchanger is not authenticated to. A
message with neither Sender nor From is refused before the first lookup, unless `o.null_sender` sends it from the
null path `<>`; so is a message whose addresses could never be sent.

With `o.dane` (the default) the MX records are asked validated by DNSSEC and an exchanger whose TLSA records DNSSEC
secures is reached only over TLS whose chain matches them (DANE, RFC 7672, before MTA-STS); a bogus answer, or one
the validator could not check, defers the domain ([options](options.md)). Each domain's
[MTA-STS](../mta_sts/README.md) policy is applied (RFC 8461 §5) unless `o.mta_sts` is false: its
record asked of DNS, the policy kept in `o.mta_sts_cache` (or the process's [cache](../mta_sts/cache/README.md))
or fetched over HTTPS with `o.tls`'s roots. Under `enforce` the exchangers that no pattern of the policy names are
passed over, and the others are taken only over STARTTLS with a certificate verified for their names, TLS 1.2 at
least; when none is left the domain's recipients are refused with `net::errc::smtp_tls_required` — a temporary
failure, never a delivery in clear text. Under `testing` the mail goes as without a policy. With `o.tls_report` set,
every session with an exchanger is recorded there for [TLS-RPT](../tls_rpt/README.md): a success, or why TLS was not
made as the policy asks — a certificate that did not verify among the reasons, under `testing` and without a policy
too, the delivery made all the same.

What a domain refused, or could not take at all, is a [rejection](rejection.md) of each of its recipients: the
reply, or a reply of code 0 with the error's text when there was none.

## Parameters

| Parameter | Description |
|---|---|
| `m` | the message |
| `o` | the waits, TLS, the resolver (`o.dns`), the port, MTA-STS and TLS-RPT, the stop, the null path (`o.null_sender`) |

## Return value

The [receipt](receipt.md): the reply of the last domain that took the message, and every recipient refused; or the error of the last domain when none took it; `EINVAL` before anything is looked up for a message without recipients, an `o.hostname` holding a control or a space, for one without a sender ("the message has no sender (From or Sender)") unless `o.null_sender`, and for an address that cannot be sent (a control, `<` or `>` in its quoted text or a domain literal, a space in a domain literal, past 1024 bytes), the sender's or a recipient's: the addresses are checked once, before the first lookup, not on each exchanger; and
`EINVAL` before anything is looked up for a message with a word no line of 998 holds in a field written as it is (what
[to_string](../../encoding/email/to_string.md) refuses).

## Complexity

A lookup a domain (two with MTA-STS, an HTTPS fetch when its policy is not kept; with DANE the MX validated, the
keys of its zones fetched when the validator lacks them, and a TLSA lookup, validated, for each exchanger of a secure
MX), a session an exchanger tried.

## Exceptions

- (1–2) `std::invalid_argument` ("sgcl::net::smtp::deliver: an empty dkim signer") when `o.dkim` holds an empty
  handle (a default-constructed [dkim::signer](../dkim/signer/README.md)), at the call: (2) before its task is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    encoding::email m;  // no recipient: nothing looked up
    m.set_from("alice@example.com");
    println("{}", net::smtp::deliver(m).error().message());
}
```

Output:

```text
smtp no recipients: Invalid argument
```

## See also

- [send](send.md)
- [dns::lookup_mx](../dns/lookup_mx.md)
- [mta_sts](../mta_sts/README.md), [tls_rpt](../tls_rpt/README.md)
- [smtp](README.md)
