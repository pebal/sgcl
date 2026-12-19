[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jwk](README.md)

# sgcl::crypto::jose::jwk::close

```cpp
void close() noexcept;
```

Ends the key's work: its key — the private half, or the octets of an oct key — is zeroed and freed, for this handle
and every copy of it, a [jwk_set](../jose-jwk_set/README.md) that holds the key among them. When no use of the key
runs, that happens at once; when a use runs on another thread, the use does it as it ends. `close()` never waits for
it. A second call, from any copy, does nothing.

After it the key does no more work:

- an operation with an [expected](../../core/expected/README.md) answers [errc::closed](../errc.md):
  [jws::verify](../jose-jws/verify.md) and [jwt::verify](../jose-jwt/verify.md) with the message
  "sgcl::crypto::jose: JWS: the key is closed", [jwe::decrypt](../jose-jwe/decrypt.md) with
  "sgcl::crypto::jose: JWE: the key is closed"; under a set the key is passed over, and the answer is `errc::closed`
  only where it could have been the one;
- one without an error channel throws `std::logic_error`: [public_key](public_key.md), [to_json](to_json.md),
  [to_private_json](to_private_json.md), [to_pem](to_pem.md), [thumbprint](thumbprint.md),
  [jws::sign](../jose-jws/sign.md), [jws::sign_json](../jose-jws/sign_json.md), [jwt::sign](../jose-jwt/sign.md),
  [jwe::encrypt](../jose-jwe/encrypt.md);
- the public facts stay: [kid](kid.md), [alg](alg.md), [use](use.md), [parameters](parameters.md) and
  [type](type.md) answer as before, [crv](crv.md) from the public members; [is_private](is_private.md) is `false`,
  and [operator==](operator_cmp.md) is `true` only with the key itself, a copy of its handle.

Without `close()` the key is zeroed when the collector takes the last handle's state, which may be long after its
last use: a program that holds a key calls `close()` where the key's work ends.

## How it works

`close()` takes no lock and waits for no use: it looks at the block of every thread that uses keys, one block a
thread, and the key is zeroed and freed by the calling thread or, when a use still runs, by the last use as it ends.
It allocates nothing.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the threads that use keys at once (a block each), and the zeroing of the key.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::jose::jwk::generate(crypto::jose::algorithm::es256, {.kid = "2026-11"});
    auto copy = key;
    auto token = crypto::jose::jws::sign(string("hello").as_span(), key);

    key.close();
    println("{}", crypto::jose::jws::verify(token, copy).error().message());
    println("{} {} {}", copy.kid(), copy.crv(), copy.is_private());
    try {
        auto pem = copy.to_pem();
    } catch (const std::exception& e) {
        println("{}", e.what());
    }
    copy.close();  // closed already: nothing more
}
```

Output:

```text
sgcl::crypto::jose: JWS: the key is closed
2026-11 P-256 false
sgcl::crypto::jose::jwk::to_pem: the key is closed
```

## See also

- [jwk_set::close](../jose-jwk_set/close.md): every key of a set
- [secret_text](../secret_text/README.md): the form of what a key writes out
- [sgcl::crypto::jose::jwk](README.md)
