[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [private_key](README.md)

# sgcl::crypto::ed448::private_key::operator=

```cpp
private_key& operator=(private_key&& other) noexcept;    // (1)
private_key& operator=(const private_key&) = delete;     // (2)
```

1. Takes the key of `other` over, in place of this key, and zeroes it in `other` with stores the compiler cannot
   drop. A key moved from becomes a key again by this assignment. Assigned to itself, a key is left as it is.
2. A key is not copied by an assignment: a second one is asked for by name, with [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the key taken over |

## Return value

`*this`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8032 §7.4's "Blank" key, in place of a generated one
    auto key = crypto::ed448::private_key::generate();
    auto blank = crypto::ed448::private_key::from_seed(encoding::hex::decode(
        "6c82a562cb808d10d632be89c8513ebf6c929f34ddfa8c9f63c9960ef6"
        "e348a3528c8a3fcc2f044e39a3fc5b94492f8f032e7549a20098f95b"));
    key = std::move(blank.value());
    println("{}", encoding::hex::encode(key.public_key().bytes()));
}
```

Output:

```text
5fd7449b59b461fd2ce787ec616ad46a1da1342485a70e1f8a0ea75d80e96778edf124769b46c7061bd6783df1e50f6cd1fa1abeafe8256180
```

## See also

- [(constructor)](ed448-private_key.md): the same for a construction
- [sgcl::crypto::ed448::private_key](README.md)
