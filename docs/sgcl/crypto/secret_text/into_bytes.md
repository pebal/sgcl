[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::secret_text::into_bytes

```cpp
secret_bytes into_bytes() && noexcept;
```

Returns the secret's storage as a `secret_bytes`, handed over without a copy: a block is passed on, inline bytes are
copied and zeroed in the secret, which is left empty. Only on an rvalue, `std::move(s).into_bytes()` or a temporary:
the secret is consumed, and the call says so at the site. The form for a text that goes where a `secret_bytes` is
owned: a field of one, or [pkcs11::session::async_login](../pkcs11-session/login.md), which takes its PIN by value.
The other way, a `secret_bytes` as text, is [the constructor](secret_text.md)'s (4).

## Parameters

None.

## Return value

The bytes of the text, as a `secret_bytes`.

## Complexity

Constant; linear in the inline bytes, at most 64.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_text pin = "1234";
    crypto::secret_bytes raw = std::move(pin).into_bytes();
    println("{} {}", raw.size(), pin.empty());
    crypto::secret_text back(std::move(raw));
    println("{} {}", back.equals("1234"), raw.empty());
}
```

Output:

```text
4 true
true true
```

## See also

- [bytes](bytes.md): the `secret_bytes` read in place
- [(constructor)](secret_text.md): a `secret_bytes` taken over as text
- [sgcl::crypto::secret_text](README.md)
