[sgcl](../../README.md) › [crypto](../README.md) › [pkcs12](README.md)

# sgcl::crypto::pkcs12::close

```cpp
void close() noexcept;
```

Ends the file's work: its key and its secret bags are zeroed and freed, for this handle, every copy of it and every
[signing_key](signing_key.md) made from it. When no use of the key runs, that happens at once; when a use runs on
another thread (a signature through a `signing_key`), the use does it as it ends, and that signature ends with the key
it began with. `close()` never waits for it. A second call, from any copy, does nothing.

After it the file gives no secret:

- [signing_key](signing_key.md), [key_pkcs8](key_pkcs8.md) and [secret](secret.md) (both forms) throw
  `std::logic_error`;
- a `signing_key` made before the close answers [errc::closed](../errc.md) in every signing function of the module
  ([x509::create_certificate](../x509-create_certificate.md), [cms::sign](../cms-sign.md),
  [tsp::respond](../tsp-respond.md), the sign forms of [cades](../cades.md), [jades](../jades.md) and
  [xades](../xades.md) among them), and [encode](encode.md), which has no error to answer with, throws
  `std::logic_error`; its [public_key_der](../x509-signing_key/public_key_der.md) answers as before;
- what is no secret stays: [certificates](certificates.md), [friendly_name](friendly_name.md),
  [key_kind](key_kind.md), [secret_count](secret_count.md), [secret_name](secret_name.md) and
  [secret_algorithm](secret_algorithm.md) answer as before.

Without `close()` the key and the secrets are zeroed when the collector takes the file's state, after the last copy
and the last `signing_key` go, which may be long after their last use: a program that reads a file calls `close()`
where the file's work ends.

## How it works

`close()` takes no lock and waits for no use: it costs one atomic store and a look at the 16 counters of the uses
running, and the zeroing of the key and the secrets, done by the calling thread or by the last use as it ends. Each use
of the key — a signature through a `signing_key`, [key_pkcs8](key_pkcs8.md), [secret](secret.md) — adds to its own work
two atomic operations on one of the 16 counters, and no allocation and no lock. Its own work is apart:
[key_pkcs8](key_pkcs8.md) and [secret](secret.md) return a copy, a [secret_bytes](../secret_bytes/README.md) that holds
up to 64 bytes in itself and more in a block of plain memory of its own, and a signature allocates its result. The end
mark and the counters take 2176 bytes of the file's state on arm64 (1088 on x86-64, computed, not yet measured).

## Parameters

None.

## Return value

None.

## Complexity

Linear in the size of the key and the secrets, which are zeroed, and the 16 counters.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    crypto::x509::certificate_template t;
    t.common_name = "example.test";
    crypto::x509::chain chain;
    chain.push_back(crypto::x509::create_certificate(t, key).value());
    auto bytes = crypto::pkcs12::encode(key, chain, crypto::secret_text("password").as_span());

    auto file = crypto::pkcs12::parse(bytes, crypto::secret_text("password").as_span()).value();
    auto copy = file;
    auto signer = file.signing_key();

    file.close();
    crypto::x509::certificate_template u;
    u.common_name = "after";
    println("{}", crypto::x509::create_certificate(u, signer).error().message());
    println("{} {}", copy.certificates().size(), copy.key_kind() == crypto::x509::key_kind::p256);
    try {
        auto pkcs8 = copy.key_pkcs8();
    } catch (const std::exception& e) {
        println("{}", e.what());
    }
    copy.close();  // closed already: nothing more
}
```

Output:

```text
sgcl::crypto::x509::signing_key: the key of a closed pkcs12 file
1 true
sgcl::crypto::pkcs12::key_pkcs8: the file is closed
```

## See also

- [signing_key](signing_key.md): the key that holds the file
- [secret_bytes](../secret_bytes/README.md): the form of what the file gives
- [sgcl::crypto::pkcs12](README.md)
