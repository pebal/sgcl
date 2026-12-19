[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::operator== (sgcl::crypto::secret_text)

```cpp
friend bool operator==(const secret_text& a, const secret_text& b) noexcept;
```

Compares the texts of two secrets in constant time, as [constant_time::equal](../constant_time/equal.md) does: when
the lengths are equal, every byte of both is read whatever they hold. The lengths are not secret: two secrets of
different lengths are unequal at once. `!=` is made from it by the compiler. There is no `<=>`: a secret has no order,
as it has no hash. A secret against a text is [equals](equals.md).

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the secrets compared |

## Return value

Whether the secrets hold the same bytes.

## Complexity

Linear in the length when the lengths are equal; constant otherwise.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

#include <compare>

using namespace sgcl;

int main() {
    crypto::secret_text first = "hunter2";
    crypto::secret_text same = "hunter2";
    crypto::secret_text other = "hunter3";
    println("{} {} {}", first == same, first == other, first != crypto::secret_text());
    println("{}", std::three_way_comparable<crypto::secret_text>);
}
```

Output:

```text
true false true
false
```

## See also

- [equals](equals.md): a secret against a text
- [constant_time::equal](../constant_time/equal.md): the comparison of any bytes
- [sgcl::crypto::secret_text](README.md)
