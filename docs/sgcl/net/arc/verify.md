[sgcl](../../README.md) › [net](../README.md) › [arc](README.md)

# sgcl::net::arc::verify, async_verify

```cpp
result verify(const string& message, const verify_options& o = {});
async::task<result> async_verify(string message, verify_options o = {}) noexcept;
```

The ARC chain of a message checked, as RFC 8617 §5.2 has it: the sets gathered (exactly one
`ARC-Authentication-Results`, `ARC-Message-Signature` and `ARC-Seal` for each instance 1 to N, N at most 50); the
newest seal's `cv=fail` ends the chain; `cv=none` for the first set and `pass` for the others; the newest message
signature verified (its key at `<s>._domainkey.<d>`, its body hash, its fields, among which `From` must be, as in
DKIM); every seal verified, the newest first, over the sets up to its own; then, the chain valid, the older message
signatures down to the first that fails, for `oldest_pass`. The hops are read before anything is verified and come
with a chain that failed too.

Each key is asked once, however many sets name it, and the body read once for each canonicalization, its hash at
every `l=` of the chain taken in the same pass; a key under `.local` is not asked of the link by multicast DNS (the
sealers' names are theirs), and nothing is asked past the options' `timeout`. A message signature older than the
newest that is not verified within the timeout counts as one that does not verify, for `oldest_pass`.

`verify` waits on the calling thread; a task awaits `async_verify`.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the message's text as it came, its line breaks CRLF (a bare LF taken as CRLF) |
| `o` | the resolver of the keys, the time `x=` is compared against, the time the verification may take |

## Return value

The [result](result.md): status `none` for a message without sets, `pass` for a valid chain, `fail` and the reason
for anything else.

## Complexity

Linear in the message for each canonicalization and `l=` of the message signatures, a DNS lookup for each distinct
key and a signature's verification for each set.

## Exceptions

- `verify`: `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- `async_verify`: none.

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
    auto r = net::arc::verify(*sealed);
    println("{} {}: {}", net::arc::to_string(r.status), r.chain.size(), r.reason);
}
```

Sample output:

```text
fail 1: no key for signature
```

## See also

- [seal](seal.md), [result](result.md)
- [smtp::check_sender](../smtp/check_sender.md)
- [arc](README.md)
