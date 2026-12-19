[sgcl](../../README.md) › [net](../README.md) › [arc](README.md)

# sgcl::net::arc::seal

```cpp
expected<string, io::error> seal(string_view message, const dkim::signer& s,
                                 const smtp::authentication_results& results, status chain,
                                 const seal_options& o = {});
```

The message with a new ARC set put first, of the next instance (RFC 8617 §5.1): `ARC-Authentication-Results` with
`results`, what this hop found of the message as it came; `ARC-Message-Signature` over the message with that field,
as DKIM signs; `ARC-Seal` over every set, this one's among them, with `cv=` the status the chain was verified with as
the message came. Both are signed with the signer's key under its `d=` and `s=`, whose record DKIM publishes. A
message without sets is sealed with `cv=none` whatever `chain` says.

A forwarder verifies on receipt ([smtp::check_sender](../smtp/check_sender.md) gives SPF, DKIM, DMARC and ARC at
once, and their [authentication_results](../smtp/sender_verdict/results.md)), changes the message, seals it with
those results and the chain's status, and sends it on.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the message's text, its line breaks CRLF (a bare LF is made CRLF) |
| `s` | the [dkim::signer](../dkim/signer/README.md) of this hop's domain; not an empty handle |
| `results` | this hop's [Authentication-Results](../smtp/authentication_results/README.md) of the message |
| `chain` | the [status](status.md) the incoming chain was verified with |
| `o` | the canonicalizations, the fields signed, the time |

## Return value

The sealed message; `net::errc::malformed_message` for a message without a head or without From, with a line of
the head that is no field, a chain already of 50 sets or with a set incomplete, or `chain` none over sets there
are; for a signer whose key is on a token ([dkim::signer::from_key](../dkim/signer/from_key.md)), the token's
error, of operation `"arc seal"`, with the token's code and message; `io::errc::closed` for a signer
[closed](../dkim/signer/close.md).

## Complexity

Linear in the message and the sets, two signatures: a key on a token makes them there, on the calling thread.

## Exceptions

`std::logic_error` when `s` is an empty handle (a default-constructed signer), at the call.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed25519::private_key::from_seed(crypto::sha256::of("the list's key"));
    net::dkim::signer s("lists.example.org", "arc1", key->to_pem().as_span());
    net::smtp::authentication_results ar("lists.example.org; spf=pass smtp.mailfrom=example.com");
    string m = "From: alice@example.com\r\nTo: list@lists.example.org\r\n"
               "Subject: Hi\r\n\r\nHello.\r\n";
    auto sealed = net::arc::seal(m, s, ar, net::arc::status::none);
    for (auto& line : sealed->split("\r\n")) {
        std::string_view v = line.as_string_view();
        if (v.starts_with("ARC-")) {
            println("{}", v.substr(0, v.find(';')));
        }
    }
}
```

Output:

```text
ARC-Seal: i=1
ARC-Message-Signature: i=1
ARC-Authentication-Results: i=1
```

## See also

- [verify](verify.md), [seal_options](seal_options.md)
- [dkim::signer](../dkim/signer/README.md)
- [arc](README.md)
