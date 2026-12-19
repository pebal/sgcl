[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jwk_set](README.md)

# sgcl::crypto::jose::jwk_set::jwk_set

```cpp
jwk_set() noexcept;                          // (1)
jwk_set(std::initializer_list<jwk> keys);    // (2)
explicit jwk_set(string_view text);          // (3)
template<size_t N>
explicit jwk_set(const char (&text)[N]);     // (4)
jwk_set(std::nullptr_t) = delete;            // (5)
```

1. An empty set.
2. A set of the keys, in their order.
3. The set of a JWK Set's JSON the program spells: [parse](parse.md)'s value. The text is given as a
   [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`, a
   `char*` or a `const char*` up to its NUL. It is read where it lies and not kept, as [parse](parse.md) reads it: a
   [secret_text](../secret_text/README.md) is given as its [as_string_view](../secret_text/as_string_view.md).
4. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (3), so an
   array never decays to a pointer read to its NUL.
5. Deleted: `jose::jwk_set(nullptr)` does not compile, nor does `jose::jwk_set(0)`, which would otherwise reach the
   text's view.

## Parameters

| Parameter | Description |
|---|---|
| `keys` | the keys |
| `text` | the JSON of a JWK Set |

## Complexity

- (1) Constant.
- (2) Linear in the number of keys.
- (3–4) Linear in the text's length.

## Exceptions

- (1–2) None.
- (3–4) `bad_expected_access<crypto::error>` with [parse](parse.md)'s error for a text that does not read.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::jose::jwk_set none;
    crypto::jose::jwk_set two{crypto::jose::jwk::generate(crypto::jose::algorithm::eddsa),
                              crypto::jose::jwk::generate(crypto::jose::algorithm::es256)};
    println("{} {}", none.size(), two.size());
}
```

Output:

```text
0 2
```

## See also

- [parse](parse.md): a set of a JWK Set's JSON
- [sgcl::crypto::jose::jwk_set](README.md)
