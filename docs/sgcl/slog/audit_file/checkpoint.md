[sgcl](../../README.md) › [slog](../README.md) › [audit_file](README.md)

# sgcl::slog::audit_file::checkpoint

```cpp
expected<void, io::error> checkpoint() const;
```

Writes a signed checkpoint now: a line `audit checkpoint` chained as the others, its `audit_sig` the Ed25519 signature
over `"sgcl-audit-v1\n" + seq + "\n" + audit_prev`, synced to the medium when `sync`. Everything up to it is then
covered: a change of any line before it breaks the chain [verify_audit](../verify_audit.md) checks. A program calls it
after a record that must not be lost without trace (a grant of rights), or before it hands its last sequence elsewhere.

## Parameters

None.

## Return value

Nothing, or the [io::error](../../io/error/README.md): `io::errc::closed` after [close](close.md), the system's error of
the write (the checkpoint not written, the file cut back to its last whole line, as a [write](write.md) refused is) or
of the sync, the error a failed file keeps (a cut that failed).

## Complexity

Constant: one line, one signature, one sync.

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
    auto key = crypto::ed25519::private_key::generate();
    auto public_key = key.public_key();
    auto audit = slog::audit_file::open("audit.log", std::move(key), {.checkpoint_every = 0}).value();
    audit.write(string("{\"msg\":\"granted\"}\n")).value();
    audit.checkpoint().value();
    println("{}", slog::verify_audit("audit.log", public_key).value().signed_through);
    audit.close().value();
}
```

Output:

```text
2
```

## See also

- [audit_options](../audit_options.md): the checkpoints by count and by time
- [sgcl::slog::audit_file](README.md)
