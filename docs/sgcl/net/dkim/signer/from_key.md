[sgcl](../../../README.md) › [net](../../README.md) › [dkim](../README.md) › [signer](README.md)

# sgcl::net::dkim::signer::from_key

```cpp
static expected<signer, io::error> from_key(string_view domain, string_view selector,
                                            const req::declares<crypto::family::signer> auto& key);
```

A signer of the domain and the selector with a private key the program holds, a failure given back rather than
thrown, as [from_pem](from_pem.md) makes one of a key in PEM. The key is a
[crypto::family::signer](../../../crypto/family/signer.md) of a kind DKIM signs with, a list the function closes:
[RSA](../../../crypto/rsa-private_key/README.md), whose signatures are `rsa-sha256` (RFC 6376 §3.3.1), or
[Ed25519](../../../crypto/ed25519-private_key/README.md), `ed25519-sha256` (RFC 8463), or a key on a PKCS #11 token,
[crypto::pkcs11::private_key](../../../crypto/pkcs11-private_key/README.md), of one of those two kinds; a key of
another type, an ECDSA key of the module or a signer of the program's own among them, does not compile. The domain
and the selector are checked as `from_pem` checks them.

A key of the module is cloned into the signer's own unmanaged block, never into managed memory, and zeroed there
by [close](close.md); the program's key stays the program's. A key on a token stays on the token: the signer
holds its handle, a copy of the program's, which is the same key. Each signature of [sign](sign.md) and of
[arc::seal](../../arc/seal.md) is then the token's, made on the calling thread, which waits for the device (about a
millisecond on an HSM, 100 to 500 ms on a smart card); an error of the token is the error of that call. The calling
thread is a task's worker where the signature is a task's ([smtp::client](../../smtp/client/README.md) with a
signer in its options signs there): the token's session signs one request at a time, so messages signed at once
queue on its lock, each holding its worker, and every other task queued on those workers waits with them; mail sent
faster than the token signs (2 to 10 a second for a card) can hold every worker and stall the program's runtime. A
server signs much mail with an HSM or a key of the module for that; what would lift it is a signature made on the
blocking pool with the worker given back meanwhile (a later package).
[record](record.md) is made of the token's public half, and [private_key_pem](private_key_pem.md) is
`std::logic_error`, since a token's key is not exported.

## Parameters

| Parameter | Description |
|---|---|
| `domain` | the signing domain, `d=` |
| `selector` | the selector, `s=` |
| `key` | the private key: a key of the module, cloned, or a key on a token, its handle held |

## Return value

The signer; an `io::error` of operation `"dkim"`: `net::errc::invalid_address` for a domain or a selector that is
no name, `crypto::errc::unsupported` for a key on a token of neither RSA nor Ed25519.

## Complexity

Linear in the size of the names and of the key.

## Exceptions

`logic_error` when a key of the module was moved from, as every operation on such a key.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

// A kind of key from_key takes
template<class K>
concept dkim_key = requires(const string& name, const K& k) {
    net::dkim::signer::from_key(name, name, k);
};

int main() {
    auto key = crypto::ed25519::private_key::generate();
    auto s = net::dkim::signer::from_key("example.com", "s1", key);
    println("{} {}", s->record_name(), s->algorithm() == net::dkim::algorithm::ed25519_sha256);
    println("{}", net::dkim::signer::from_key("example..com", "s1", key).has_value());
    println("{} {}", dkim_key<crypto::rsa::private_key>, dkim_key<crypto::p256::private_key>);
}
```

Output:

```text
s1._domainkey.example.com true
false
true false
```

A key on a token, which signs there and is not exported:

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    session->login(crypto::secret_text("1234").as_span());
    auto key = session->generate(crypto::x509::key_kind::ed25519, {.label = "dkim"});

    auto s = net::dkim::signer::from_key("example.com", "card", *key);
    println("{}", s->record().substr(0, 22));
    string m =
        "From: alice@example.com\r\nTo: bob@example.org\r\nSubject: Hi\r\n\r\nHello, Bob.\r\n";
    println("{}", s->sign(m)->starts_with("DKIM-Signature: v=1; a=ed25519-sha256;"));
    try {
        s->private_key_pem();
    } catch (const logic_error&) {
        println("not exported");
    }
}
```

Output:

```text
v=DKIM1; k=ed25519; p=
true
not exported
```

## See also

- [from_pem](from_pem.md): a signer of a key in PEM
- [generate](generate.md): a signer of a new key
- [crypto::family::signer](../../../crypto/family/signer.md): the keys that sign
- [crypto::pkcs11::private_key](../../../crypto/pkcs11-private_key/README.md): a key on a token
- [sgcl::net::dkim::signer](README.md)
