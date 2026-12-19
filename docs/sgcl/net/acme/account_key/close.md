[sgcl](../../../README.md) › [net](../../README.md) › [acme](../README.md) › [account_key](README.md)

# sgcl::net::acme::account_key::close

```cpp
void close() noexcept;
```

Ends the key's work: its private key is zeroed and freed, for this handle and every copy of it, the options of a
[client](../client/README.md) and of a [manager](../manager/README.md) among them; it is the
[close](../../../crypto/jose-jwk/close.md) of the key's [jwk](jwk.md). When no signature runs, that happens at once;
when one runs on another thread, the signature does it as it ends. `close()` never waits for it. A second call, from
any copy, does nothing.

After it the key does no more work:

- every request a client signs with it answers an [io::error](../../../io/error/README.md) of code
  `io::errc::closed`, of the request's operation, before it is sent;
- [to_pem](to_pem.md) throws `std::logic_error`;
- [algorithm](algorithm.md), [jwk](jwk.md), [thumbprint](thumbprint.md), [key_authorization](key_authorization.md)
  and [operator==](operator_cmp.md) answer as before.

Without `close()` the key is zeroed when the collector takes the state after the last copy goes, which may be long
after its last use: a program that holds a key calls `close()` where the key's work ends.

## How it works

The key's state adds one word, the mark of its end. A signature publishes the state in its thread's block and clears it
as it ends: one atomic store each, on the signing thread, with no allocation once its thread has a block: a thread's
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
#include <sgcl/io.h>
#include <sgcl/net/acme.h>

using namespace sgcl;

int main() {
    net::acme::account_key key;
    auto copy = key;

    key.close();
    println("{}", copy.thumbprint() == key.thumbprint());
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
true
sgcl::crypto::jose::jwk::to_pem: the key is closed
```

## See also

- [to_pem](to_pem.md): the key kept, before it is closed
- [client](../client/README.md): what signs with it
- [sgcl::net::acme::account_key](README.md)
