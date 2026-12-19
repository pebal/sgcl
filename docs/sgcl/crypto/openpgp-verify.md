[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::verify

```cpp
[[nodiscard]] vector<verification> verify(span<const byte> data, span<const byte> signature,
                                          const vector<certificate>& keys);
```

Checks the detached signatures in `signature`, one or more, armored or binary, over `data`, against the keys of the
certificates `keys`, and returns one [verification](openpgp-verification.md) per signature found: valid or not, by
which certificate, when, and why not. Each signature is found by its issuer (the Issuer Fingerprint, else the Issuer
Key ID) among the primary keys and subkeys given; one naming no issuer is tried against every signing key given. A
signature is valid when it verifies, its key may sign, was neither revoked nor expired when it was made, and the
signature has not expired. v6 and v4 signatures are read; v3, SHA-1 and MD5 ones are reported not valid. A signed
message is not a detached signature: it is [verify_message](openpgp-verify_message.md)'s.

## How it works

The data is hashed once per distinct hash, salt and form (binary or text) and the state kept, so that each signature
costs its trailer, and copies of one signature cost nothing more: byte-identical signatures are checked once, each
copy getting the first's result. One call hashes at most 16 times the data and 16 MiB, checks at most 1024
signatures, and runs at most 1024 public-key operations and one more per signing key given; a signature past any of
these is reported `"not checked: …"`. So a call costs at most (1024 + the signing keys given) public-key operations,
whatever the signature holds.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the data signed |
| `signature` | the detached signatures, armored or binary |
| `keys` | the certificates the signatures are checked against |

## Return value

One [verification](openpgp-verification.md) per signature; a single one, not valid, with the reason, for a signature
that cannot be read (`"no signature (a signed message is read by verify_message)"` for an empty one, a packet of
another type among them).

## Complexity

Linear in the size of `data` and of `signature`. A signature that names its issuer costs at most one public-key
operation, one that names none one per signing key given; byte-identical copies are checked once. A call runs at most
1024 public-key operations and one more per signing key given.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto ada = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    auto bob = crypto::openpgp::secret_key::generate({.user_ids = {"Bob <bob@example.org>"}});

    // two signatures over one release, one file
    auto both = crypto::openpgp::sign(string("release 1.4.2").as_span(), ada, {.armor = false});
    both.append_range(
        crypto::openpgp::sign(string("release 1.4.2").as_span(), bob, {.armor = false}));

    vector<crypto::openpgp::certificate> keys = {ada.public_certificate()};
    for (const auto& v : crypto::openpgp::verify(string("release 1.4.2").as_span(), both, keys)) {
        println("{} {}", v.valid, v.valid ? "Ada" : v.reason);
    }
}
```

Output:

```text
true Ada
false no key
```

## See also

- [sign](openpgp-sign.md): the reverse
- [verify_message](openpgp-verify_message.md): a signed message
- [verification](openpgp-verification.md): what each check gives
- [sgcl::crypto::openpgp](openpgp.md)
