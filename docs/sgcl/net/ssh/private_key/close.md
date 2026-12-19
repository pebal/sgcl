[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [private_key](README.md)

# sgcl::net::ssh::private_key::close

```cpp
void close() noexcept;
```

Ends the key's work: its private half is zeroed and freed, for this handle and every copy of it, the options of a
[client](../client/README.md) or a [server](../server/README.md) among them. When no signature runs, that happens at
once; when one runs on another thread, the signature does it as it ends. `close()` never waits for it. A second call,
from any copy, does nothing, and so does a call on an empty key.

After it the key does no more work:

- an operation with an [expected](../../../core/expected/README.md) answers an
  [io::error](../../../io/error/README.md) of code `io::errc::closed`: a client's login by the key (operation
  `"ssh"`), a server's key exchange that signs with it as its host key, which ends that connection, [save](save.md)
  (`"ssh save"`) and an [agent::add](../agent/add.md) of it (`"ssh agent add"`); a session made before goes on;
- [sign](sign.md), [to_openssh](to_openssh.md) and [with_comment](with_comment.md) throw `std::logic_error`;
- [public_key](public_key.md), [type](type.md), [comment](comment.md) and [operator bool](operator_bool.md) answer as
  before.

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
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    auto key = net::ssh::private_key::generate(net::ssh::key_type::ed25519);
    auto copy = key;

    key.close();
    println("{}", copy.public_key().to_string().as_string_view().starts_with("ssh-ed25519 "));
    try {
        auto signature = copy.sign(string("data").as_span());
    } catch (const std::exception& e) {
        println("{}", e.what());
    }
    copy.close();  // closed already: nothing more
}
```

Output:

```text
true
sgcl::net::ssh::private_key::sign: the key is closed
```

## See also

- [save](save.md): the key kept, before it is closed
- [sgcl::net::ssh::private_key](README.md)
