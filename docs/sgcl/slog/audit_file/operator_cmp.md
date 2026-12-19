[sgcl](../../README.md) › [slog](../README.md) › [audit_file](README.md)

# sgcl::slog::operator==, operator!= (sgcl::slog::audit_file)

```cpp
friend bool operator==(const audit_file& a, const audit_file& b) noexcept;
```

Checks whether `a` and `b` are handles of the same audit file, made by one [open](open.md). A hidden friend; `a != b`
is rewritten to it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when `a` and `b` refer to the same file.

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
    auto a = slog::audit_file::open("a.log", crypto::ed25519::private_key::generate()).value();
    auto copy = a;
    auto b = slog::audit_file::open("b.log", crypto::ed25519::private_key::generate()).value();
    println("{} {}", a == copy, a != b);
    a.close().value();
    b.close().value();
}
```

Output:

```text
true true
```

## See also

- [sgcl::slog::audit_file](README.md)
