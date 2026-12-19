[sgcl](../../README.md) › [slog](../README.md) › [audit_file](README.md)

# sgcl::slog::audit_file::close

```cpp
expected<void, io::error> close() const;
```

Ends the file: a last checkpoint unless the last line is one, a sync when `sync`, then the file closed for every copy
of the handle and the private key let go of, its bytes zeroed, whatever the checkpoint and the close gave. A part line
still held is not written. A failed file (a [write](write.md) refused whose cut failed) gets no checkpoint: it is
closed, its key let go of, and its error returned. A write or a [checkpoint](checkpoint.md) after it is
`io::errc::closed`, refused before the key would be needed; a second close does nothing. A file never closed is
closed by the collector without its last checkpoint, and keeps its key and its descriptor until then: its last records
then verify as [tail_unsigned](../audit_report.md).

## Parameters

None.

## Return value

Nothing, or the [io::error](../../io/error/README.md) of the last checkpoint or of the close, or the error a failed
file keeps.

## Complexity

Constant: one checkpoint.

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
    auto audit = slog::audit_file::open("audit.log", crypto::ed25519::private_key::generate()).value();
    audit.write(string("{\"msg\":\"done\"}\n")).value();
    audit.close().value();
    println("{}", audit.sequence());  // the line and its checkpoint
    println("{}", audit.write(string("{}\n")).error().is_closed());
    println("{}", bool(audit.close()));
}
```

Output:

```text
2
true
true
```

## See also

- [checkpoint](checkpoint.md)
- [sgcl::slog::audit_file](README.md)
