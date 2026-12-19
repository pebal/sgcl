[sgcl](../README.md) › [crypto](README.md) › [hpke](hpke.md)

# sgcl::crypto::hpke::options

```cpp
#include <sgcl/crypto/hpke.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::hpke {
    struct options {
        secret_bytes psk;
        secret_bytes psk_id;
    };
}
```

`sgcl::crypto::hpke::options` are the pre-shared key of the PSK mode (RFC 9180 §5.1), given to
[sender::setup](hpke-sender/setup.md) and [recipient::setup](hpke-recipient/setup.md): only a sender that knows the
PSK could have sealed the messages. The sender's key of the auth mode is a parameter of its own of the two setups;
with both, the mode is auth-PSK.

## Rules

- The PSK and its id are secrets of the options' own, two [secret_bytes](secret_bytes/README.md) set by name
  (`.psk = key.clone()`, `crypto::secret_bytes(s)` of a [secret](secret/README.md)`<N>`) and zeroed when the options
  go. The options are move-only, as the secrets are, and the setups take them by `const&`, read them during the call
  and keep nothing of them.
- A PSK and its id are given together or not at all; the PSK should have 32 bytes of entropy (RFC 9180 §9.5), and
  one shorter than 32 bytes is refused: a broken contract on the sender's side, `std::invalid_argument`, and
  `errc::malformed` on the recipient's. A short one could be guessed offline from one sealed message; the length is
  what can be checked, the entropy is the program's.

## Member objects

| Member | Description |
|---|---|
| `psk` | the pre-shared key, at least 32 bytes; empty, the default: none |
| `psk_id` | its id, which both sides know it by; empty with `psk` |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::hpke::private_key::generate(crypto::hpke::kem::dhkem_x25519);
    const crypto::hpke::options o{
        .psk = crypto::secret_text("a pre-shared key of 32 bytes ...").into_bytes(),
        .psk_id = crypto::secret_text("2026").into_bytes(),
    };
    const string info = "app";
    auto s = crypto::hpke::sender::setup(key.public_key(), {}, info.as_span(), o);
    auto sealed = s->seal(string("from one who knows the key").as_span());
    auto r = crypto::hpke::recipient::setup(s->enc(), key, {}, info.as_span(), o);
    println("{}", string(r->open(sealed).value()));
}
```

Output:

```text
from one who knows the key
```

## See also

- [sender::setup](hpke-sender/setup.md), [recipient::setup](hpke-recipient/setup.md)
- [sgcl::crypto::hpke](hpke.md)
