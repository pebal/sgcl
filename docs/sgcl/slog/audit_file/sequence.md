[sgcl](../../README.md) › [slog](../README.md) › [audit_file](README.md)

# sgcl::slog::audit_file::sequence

```cpp
uint64_t sequence() const noexcept;
```

Returns the sequence of the last line written, checkpoints and continue lines counted: 0 for a new file. What the
files alone cannot show — the newest whole files removed — shows against a sequence kept elsewhere: a program sends it
to another host or log at each checkpoint, and compares [verify_audit](../verify_audit.md)'s `signed_through` and
`records` with it.

## Parameters

None.

## Return value

The sequence.

## Complexity

Constant: read under the file's lock.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>
#include <sgcl/slog/audit.h>

using namespace sgcl;

int main() {
    auto audit = slog::audit_file::open("audit.log", crypto::ed25519::private_key::generate(),
                                        {.checkpoint_every = 3}).value();
    slog::logger log(slog::options{.out = audit, .json = true});
    println("{}", audit.sequence());
    for (const char* user : {"ann", "bob", "eve"}) {
        log.info("login", "user", user);
    }
    println("{}", audit.sequence());  // three records and a checkpoint
    audit.close().value();
}
```

Output:

```text
0
4
```

## See also

- [verify_audit](../verify_audit.md)
- [sgcl::slog::audit_file](README.md)
