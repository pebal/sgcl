[sgcl](../../README.md) › [slog](../README.md) › [audit_file](README.md)

# sgcl::slog::audit_file::path

```cpp
string path() const noexcept;
```

Returns the path of the audit file, as [open](open.md) was given it: the file written now, a rotated one being
`path.<its last sequence>`.

## Parameters

None.

## Return value

The path.

## Complexity

Constant.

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
    println("{}", audit.path());
    audit.close().value();
}
```

Output:

```text
audit.log
```

## See also

- [sgcl::slog::audit_file](README.md)
