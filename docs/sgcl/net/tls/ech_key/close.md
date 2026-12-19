[sgcl](../../../README.md) › [net](../../README.md) › [tls](../README.md) › [ech_key](README.md)

# sgcl::net::tls::ech_key::close

```cpp
void close() noexcept;
```

Ends the key's work: its HPKE private key is zeroed and freed, for this handle and every copy of it, the
[configs](../config.md) that hold it among them. When no hello is being opened, that happens at once; when one is on
another thread, its opening does it as it ends. `close()` never waits for it. A second call, from any copy, does
nothing.

After it the key does no more work:

- a server's handshake whose hello is sealed to the key ends with an [io::error](../../../io/error/README.md) of code
  `io::errc::closed`, and the client is sent `internal_error`; the server never falls back to answering the outer
  hello;
- [private_key](private_key.md) throws `std::logic_error`;
- [config](config.md), [config_id](config_id.md), [public_name](public_name.md) and [retry](retry.md) answer as
  before, and [ech_config_list](../ech_config_list.md) still lists the key: a server publishes its configs apart from
  its keys, so the program stops publishing a key it closes.

Without `close()` the key is zeroed when the collector takes the state after the last copy goes, which may be long
after its last use: a program that holds a key calls `close()` where the key's work ends.

## How it works

The key's state adds one word, the mark of its end. Opening a hello publishes the state in its thread's block and clears
it as it ends: one atomic store each, on the handshake's thread, with no allocation once its thread has a block: a
thread's first use of a key makes that block (336 bytes of plain memory on arm64, never freed, handed to a later thread
when its thread ends; the costs as [jose::jwk](../../../crypto/jose-jwk/README.md) gives them). `close()` takes no lock
and waits for no handshake: it sets the mark and looks at the block of every thread that uses keys, and the key is
zeroed and freed by the calling thread or, when a hello is still being opened, by that opening as it ends. It allocates
nothing.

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
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    auto key = net::tls::ech_key::generate("public.example");
    auto copy = key;

    key.close();
    println("{} {}", copy.public_name(), net::tls::ech_config_list({copy}) == net::tls::ech_config_list({key}));
    try {
        auto secret = copy.private_key();
    } catch (const std::exception& e) {
        println("{}", e.what());
    }
    copy.close();  // closed already: nothing more
}
```

Output:

```text
public.example true
sgcl::net::tls::ech_key::private_key: the key is closed
```

## See also

- [generate](generate.md): the next key, for a rotation
- [ech_config_list](../ech_config_list.md)
- [sgcl::net::tls::ech_key](README.md)
