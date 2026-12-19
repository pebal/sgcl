[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::secret_text::equals

```cpp
bool equals(string_view text) const noexcept;
```

Compares the secret with a text in constant time, as [constant_time::equal](../constant_time/equal.md) does: when
the lengths are equal, every byte of both is read whatever they hold. The lengths are not secret, and a text of
another length is unequal at once. For a password checked against the one stored, a token against the one a request
carries: never `as_string_view() == text`, which stops at the first byte that differs and tells, by its time, how
many bytes matched. A secret against a secret is [operator==](operator_cmp.md).

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text compared with |

## Return value

Whether the secret holds the same bytes as `text`.

## Complexity

Linear in the length when the lengths are equal; constant otherwise.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_text stored = "hunter2";
    println("{} {} {}", stored.equals("hunter2"), stored.equals("hunter3"),
            stored.equals("hunter"));
}
```

Output:

```text
true false false
```

## See also

- [operator==](operator_cmp.md): two secrets compared
- [constant_time::equal](../constant_time/equal.md): the comparison of any bytes
- [sgcl::crypto::secret_text](README.md)
