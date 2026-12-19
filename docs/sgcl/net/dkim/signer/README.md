[sgcl](../../../README.md) › [net](../../README.md) › [dkim](../README.md)

# sgcl::net::dkim::signer

```cpp
#include <sgcl/net/dkim.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::dkim {
    class signer;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dkim::signer` is a signing identity of DKIM: the domain that signs (`d=`), the selector under which its
key is published (`s=`), and the private key, RSA or Ed25519, read from PEM, made new, or a key the program holds,
on a PKCS #11 token too. [record](record.md) is the TXT record to publish at [record_name](record_name.md),
[private_key_pem](private_key_pem.md) the key to keep; [sign](sign.md) signs with it, and so does an [smtp::client](../../smtp/client/README.md) whose options name it.

## Rules

- A handle of one word whose state is made by the constructor that takes a key: a copy is the same signer, sharing the
  key, and a moved-from signer is the same signer, a move of the word being a copy. A signer takes part in the atomics
  by its word ([atomic](../../../core/atomic-handle/README.md)), compared by identity.
- **The empty handle.** A default-constructed signer holds none (`!s`): `operator bool` and `==` work on it, and every
  other operation, [arc::seal](../../arc/seal.md) with it too, throws `std::logic_error` ("sgcl::net::dkim::signer: an
  operation on an empty handle (default-constructed)") at the call. A signer is given to it by an assignment. Where
  the library keeps a signer, in the `dkim` of [smtp::options](../../smtp/options.md), an empty one is refused at the
  call with `std::invalid_argument`, an async form's before its task is made: by [smtp::send](../../smtp/send.md),
  [deliver](../../smtp/deliver.md), [client::connect](../../smtp/client/connect.md) and their async forms
  ("sgcl::net::smtp::send: an empty dkim signer", `deliver` and `client::connect` in its place), and by
  [tls_rpt::send](../../tls_rpt/send.md) and `async_send` ("sgcl::net::tls_rpt::send: an empty dkim signer"). No other
  type of the library keeps a signer.
- The key lives outside the managed heap, never copied; its words are zeroed by [close](close.md), the end of the
  signer's work, for every copy. A key on a token stays there, the signer holding its handle.
- The domain and the selector are kept in lower case.

## Member types

| Type | Definition |
|---|---|
| [fields](../signer-fields.md) | the domain, the selector and the key by name, for the constructor, from_pem and generate |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](signer.md) | an empty handle, a signer of a key in PEM, or a copy that shares one |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another signer |
| [from_pem](from_pem.md) | a signer of a key in PEM, a failure as an error |
| [from_key](from_key.md) | a signer of an RSA or Ed25519 key the program holds, on a token too, a failure as an error |
| [generate](generate.md) | a signer of a new key |
| [domain](domain.md) | `d=` |
| [selector](selector.md) | `s=` |
| [algorithm](algorithm.md) | the key's algorithm |
| [record_name](record_name.md) | where the key's record is published |
| [record](record.md) | the TXT record to publish |
| [private_key_pem](private_key_pem.md) | the private key as PEM |
| [sign](sign.md) | the message with a `DKIM-Signature` field put first |
| [close](close.md) | the end of the signer's work: its key zeroed, for every copy |
| [operator bool](operator_bool.md) | whether it holds a signer |
| [operator==](operator_cmp.md) | whether two handles are the same signer |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto s = net::dkim::signer::generate({.domain = "example.com", .selector = "s2026"});
    println("{} IN TXT \"{}...\"", s.record_name(), s.record().as_string_view().substr(0, 24));
    io::write_file("dkim.pem", s.private_key_pem().as_span());

    net::dkim::signer again({.domain = "example.com", .selector = "s2026",
                             .key_pem = crypto::secret_text(crypto::read_secret("dkim.pem").value())});
    println("{}", again.record() == s.record());
}
```

Output:

```text
s2026._domainkey.example.com IN TXT "v=DKIM1; k=rsa; p=MIIBIj..."
true
```

## See also

- [sign](sign.md)
- [dkim](../README.md)
