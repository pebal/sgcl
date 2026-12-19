[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [secret_key](README.md)

# sgcl::crypto::openpgp::secret_key::close

```cpp
void close() noexcept;
```

Ends the key's work: the secret parts of its keys are zeroed and freed, for every handle of the key, a key moved from
among them (a move copies the handle's one word). When no use of the secrets runs, that happens at once; when one
runs on another thread, the use does it as it ends. `close()` never waits for it. A second call does nothing. A key
made by [clone](clone.md) has secrets of its own and is closed by its own `close()`.

After it the key does no more work:

- [public_certificate](public_certificate.md), [to_armor](to_armor.md) (both forms), [clone](clone.md) and
  [sign](../openpgp-sign.md) throw `std::logic_error`;
- [encrypt](../openpgp-encrypt.md) with it as the signer and [decrypt](../openpgp-decrypt.md) with it among the keys
  answer [errc::closed](../errc.md);
- [decrypt_stream](../openpgp-decrypt_stream.md) with it among the keys answers an
  [io::error](../../io/error/README.md) of code `io::errc::closed`.

Without `close()` the secrets are zeroed when the collector takes the key's state, which may be long after their last
use: a program calls `close()` where the key's work ends.

## How it works

`close()` takes no lock and waits for no use: one atomic store and a look at the 16 counters of the uses running, and
the zeroing of the secrets, done by the calling thread or by the last use as it ends. [decrypt](../openpgp-decrypt.md)
and [decrypt_stream](../openpgp-decrypt_stream.md) hold the keys they are given only until a key has given the
session key, so a key closed while a stream is decrypted is zeroed at once, the stream going on under its session key.
Nothing is allocated.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the size of the secrets, which are zeroed, and the 16 counters.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

#include <utility>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    vector<crypto::openpgp::certificate> to = {key.public_certificate()};
    auto message = crypto::openpgp::encrypt(string("for Ada").as_span(), to);
    vector<crypto::openpgp::secret_key> keys;
    keys.push_back(std::move(key));

    keys[0].close();
    println("{}", crypto::openpgp::decrypt(message.value(), keys).error().message());
    try {
        auto signature = crypto::openpgp::sign(string("release 1.4.2").as_span(), keys[0]);
    } catch (const std::exception& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
OpenPGP: decrypt: a key given is closed
sgcl::crypto::openpgp::sign: the key is closed
```

## See also

- [clone](clone.md): a key with secrets of its own
- [sgcl::crypto::openpgp::secret_key](README.md)
