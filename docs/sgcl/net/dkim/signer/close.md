[sgcl](../../../README.md) › [net](../../README.md) › [dkim](../README.md) › [signer](README.md)

# sgcl::net::dkim::signer::close

```cpp
void close() noexcept;
```

Ends the signer's work: its private key is zeroed and freed, for this handle and every copy of it, the `dkim` of an
[smtp::options](../../smtp/options.md) among them. When no signature runs, that happens at once; when one runs on
another thread, the signature does it as it ends. `close()` never waits for it. A second call, from any copy, does
nothing, and so does a call on an empty signer. A key on a PKCS #11 token stays on the token: the signer stops signing
with it.

After it the signer does no more work:

- [sign](sign.md) answers an [io::error](../../../io/error/README.md) of code `io::errc::closed`, and so do
  [arc::seal](../../arc/seal.md) and an smtp client that signs with it;
- [record](record.md) and [private_key_pem](private_key_pem.md) throw `std::logic_error`;
- [domain](domain.md), [selector](selector.md), [algorithm](algorithm.md), [record_name](record_name.md),
  [operator bool](operator_bool.md) and [operator==](operator_cmp.md) answer as before.

Without `close()` the key is zeroed when the collector takes the state after the last copy goes, which may be long
after its last use: a program that holds a signer calls `close()` where its work ends.

## How it works

The signer's state adds one word, the mark of its end. A signature publishes the state in its thread's block and clears
it as it ends: one atomic store each, on the signing thread, with no allocation once its thread has a block: a thread's
first use of a key makes that block (336 bytes of plain memory on arm64, never freed, handed to a later thread when its
thread ends; the costs as [jose::jwk](../../../crypto/jose-jwk/README.md) gives them). `close()` takes no lock and waits
for no signature: it sets the mark and looks at the block of every thread that uses keys, and the key is zeroed and
freed by the calling thread or, when a signature still runs, by the last one as it ends. It allocates nothing.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the threads that use keys at once, and the zeroing of the key.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed25519::private_key::from_seed(crypto::sha256::of("the example's key"));
    net::dkim::signer s({.domain = "example.com", .selector = "s2026", .key_pem = key->to_pem()});
    auto copy = s;

    s.close();
    string m = "From: alice@example.com\r\nTo: bob@example.org\r\nSubject: Hi\r\n\r\nHello, Bob.\r\n";
    println("{}", copy.sign(m).error().message());
    println("{}", copy.record_name());
    try {
        auto record = copy.record();
    } catch (const std::exception& e) {
        println("{}", e.what());
    }
    copy.close();  // closed already: nothing more
}
```

Output:

```text
dkim sign the signer is closed: stream closed
s2026._domainkey.example.com
sgcl::net::dkim::signer::record: the signer is closed
```

## See also

- [private_key_pem](private_key_pem.md): the key kept, before it is closed
- [sign](sign.md)
- [sgcl::net::dkim::signer](README.md)
