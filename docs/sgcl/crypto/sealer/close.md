[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::close

```cpp
void close() noexcept;
```

Ends the set's work: its keys are zeroed and their block freed, for this handle and every copy of it. When no use of
the keys runs, that happens at once; when one runs on another thread, the use does it as it ends. `close()` never
waits for it. A second call, from any copy, does nothing.

After it the set does no more work:

- an operation with an [expected](../../core/expected/README.md) answers [errc::closed](../errc.md):
  [open](open.md), [open_secret](open_secret.md), [verify_token](verify_token.md), [open_token](open_token.md),
  [rewrap](rewrap.md), [to_keyring](to_keyring.md);
- the stream forms answer an [io::error](../../io/error/README.md) of code `io::errc::closed`:
  [seal_stream](seal_stream.md), [open_stream](open_stream.md);
- the others throw `std::logic_error`: [rotate](rotate.md), [retire](retire.md), [keys](keys.md), [seal](seal.md),
  [sign_token](sign_token.md), [seal_token](seal_token.md), [export_keys](export_keys.md).

A set made from this one by [rotate](rotate.md) or [retire](retire.md) has keys of its own and is closed by its own
`close()`. Without `close()` the keys are zeroed when the collector takes the state after its last copy goes, which
may be long after their last use: a program calls `close()` where the set's work ends.

## How it works

`close()` takes no lock and waits for no use: one atomic store and a look at the 16 counters of the uses running, and
the zeroing of the keys, done by the calling thread or by the last use as it ends. A stream holds the set only while
its data key is wrapped or unwrapped, so a stream past its header goes on under its own data key. Nothing is
allocated.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the keys, which are zeroed, and the 16 counters.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();
    auto copy = keys;
    auto sealed = keys.seal(string("user=42").as_span(), "session");

    keys.close();
    println("{}", copy.open(sealed, "session").error().message());
    try {
        auto again = copy.seal(string("user=43").as_span(), "session");
    } catch (const std::exception& e) {
        println("{}", e.what());
    }
    copy.close();  // closed already: nothing more
}
```

Output:

```text
sgcl::crypto::sealer::open: the key set is closed
sgcl::crypto::sealer::seal: the key set is closed
```

## See also

- [rotate](rotate.md): a new set, whose keys are its own
- [secret_bytes](../secret_bytes/README.md): the form of a key the program holds
- [sgcl::crypto::sealer](README.md)
