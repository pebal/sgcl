[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tsig_key](README.md)

# sgcl::net::dns::tsig_key::close

```cpp
void close() noexcept;
```

Ends the key's work: its secret is zeroed and freed, for this handle and every copy of it, the `update_options` of a
client and the keys of a [name_server](../dns-name_server/README.md) among them. When no use of the key runs, that
happens at once; when a use runs on another thread, the use does it as it ends. `close()` never waits for it. A second
call, from any copy, does nothing, and so does a call on an empty key.

After it the key does no more work:

- an operation with an [expected](../../core/expected/README.md) answers an [io::error](../../io/error/README.md) of
  code `io::errc::closed`: an update signed by it ([send_update](../dns/send_update.md), of operation
  `"dns update"`) and the check of its answer, and the signing of a zone transfer (`"zone transfer"`);
- a name server that checks a request signed by the key answers it `BADKEY`, as for a key it does not know; one that
  checked it before the close answers it so too, never unsigned, and ends a transfer signed by the key with that
  answer;
- [to_string](to_string.md) throws `std::logic_error`;
- [name](name.md), [algorithm](algorithm.md), [operator bool](operator_bool.md) and [operator==](operator_cmp.md)
  answer as before.

Without `close()` the secret is zeroed when the collector takes the state after the last copy goes, which may be long
after its last use: a program that holds a key calls `close()` where the key's work ends.

## How it works

The key's state adds one word, the mark of its end. A use (a MAC made or checked) publishes the state in its thread's
block and clears it as it ends: one atomic store each, on the using thread, with no allocation once its thread has a
block: a thread's first use of a key makes that block (336 bytes of plain memory on arm64, never freed, handed to a
later thread when its thread ends; the costs as [jose::jwk](../../crypto/jose-jwk/README.md) gives them). `close()`
takes no lock and waits for no use: it sets the mark and looks at the block of every thread that uses keys, and the
secret is zeroed and freed by the calling thread or, when a use still runs, by the last use as it ends. It allocates
nothing.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the threads that use keys at once, and the zeroing of the secret.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto key = net::dns::tsig_key::generate("update-key.");
    auto copy = key;

    key.close();
    println("{} {}", copy.name(), copy.algorithm() == net::dns::tsig_algorithm::hmac_sha256);
    try {
        auto clause = copy.to_string();
    } catch (const std::exception& e) {
        println("{}", e.what());
    }
    copy.close();  // closed already: nothing more
}
```

Output:

```text
update-key. true
sgcl::net::dns::tsig_key::to_string: the key is closed
```

## See also

- [to_string](to_string.md): the key written out, before it is closed
- [crypto::jose::jwk::close](../../crypto/jose-jwk/close.md): the same end for a key of crypto
- [sgcl::net::dns::tsig_key](README.md)
