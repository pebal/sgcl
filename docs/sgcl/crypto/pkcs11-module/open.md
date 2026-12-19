[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [module](README.md)

# sgcl::crypto::pkcs11::module::open

```cpp
[[nodiscard]] expected<session, error> open(uint64_t slot, bool read_write = false) const;              // (1)
[[nodiscard]] expected<session, error> open(string_view token_label, bool read_write = false) const;    // (2)
```

A [session](../pkcs11-session/README.md) with a token (C_OpenSession, serial):

1. the token of the slot;
2. the token of the label, the first slot whose token has it.

A read-write session (`read_write`) is needed to make, store or destroy objects on the token.

## Parameters

| Parameter | Description |
|---|---|
| `slot` | (1) the slot's id |
| `token_label` | (2) the token's label ([token_info](../pkcs11-token_info.md)`::label`) |
| `read_write` | a read-write session (CKF_RW_SESSION) |

## Return value

The session, or a [crypto::error](../error/README.md): `errc::unavailable` for a slot without a token or a call
that fails, (2) `errc::not_found` for no token of the label.

## Complexity

- (1) Constant.
- (2) Linear in the number of slots.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    auto s = hsm.open(0);
    println("{}", s.has_value());
    println("{}", hsm.open("absent").error().message());
}
```

Output:

```text
true
sgcl::crypto::pkcs11: no token of the label absent
```

## See also

- [session](../pkcs11-session/README.md)
- [sgcl::crypto::pkcs11::module](README.md)
