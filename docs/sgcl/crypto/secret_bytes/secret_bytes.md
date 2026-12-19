[sgcl](../../README.md) › [crypto](../README.md) › [secret_bytes](README.md)

# sgcl::crypto::secret_bytes::secret_bytes

```cpp
secret_bytes() noexcept = default;                     // (1)
explicit secret_bytes(size_t n) noexcept;              // (2)
template<size_t N>
explicit secret_bytes(const secret<N>& s) noexcept;    // (3)
secret_bytes(secret_bytes&&) noexcept = default;       // (4)
secret_bytes(const secret_bytes&) = delete;            // (5)
```

1. Empty. Nothing is allocated.
2. `n` bytes, all zero, to be written through [as_span](as_span.md): up to 64 in the object itself, past that in a
   block of plain memory of exactly `n`.
3. A copy of the `N` bytes of a [secret\<N\>](../secret/README.md), asked for by name, for what takes a
   `secret_bytes` (a field of [hpke::options](../hpke-options.md) or [blake2_options](../blake2_options.md)); `s` stays
   as it was, and the copy is zeroed when it goes as every `secret_bytes` is.
4. Takes the bytes of the other secret over: a block is handed on, inline bytes are copied and zeroed in the other
   secret. The other secret is left empty.
5. A secret is not copied by a constructor: a copy is asked for by name, with [clone](clone.md).

The destructor zeroes what the secret held, with stores the compiler cannot drop, and frees its block.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the number of bytes |
| `s` | the secret whose bytes are copied |

## Complexity

- (1) Constant. (4) Linear in the inline bytes, at most 64.
- (2) Linear in `n`; (3) in `N`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_bytes none;
    crypto::secret_bytes key(32);
    crypto::random::fill(key);

    crypto::secret_bytes moved(std::move(key));
    println("{} {} {}", none.empty(), key.empty(), moved.size());

    auto alice = crypto::x25519::private_key::generate();
    auto bob = crypto::x25519::private_key::generate();
    crypto::secret<32> shared = alice.shared_secret(bob.public_key()).value();
    crypto::secret_bytes copy(shared);
    println("{} {}", copy.size(), crypto::constant_time::equal(copy, shared));
}
```

Output:

```text
true true 32
32 true
```

## See also

- [operator=](operator_assign.md): the move by an assignment
- [clone](clone.md): a copy by name
- [resize](resize.md): changes the number of bytes
- [sgcl::crypto::secret_bytes](README.md)
