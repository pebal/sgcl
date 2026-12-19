[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jwe](README.md)

# sgcl::crypto::jose::jwe::jwe

```cpp
explicit jwe(string_view compact);         // (1)
template<size_t N>
explicit jwe(const char (&compact)[N]);    // (2)
jwe(const jwe& other) noexcept;            // (3)
jwe(std::nullptr_t) = delete;              // (4)
```

1. The encryption of a text the program spells: [parse](parse.md)'s value. Input is parsed; a text the program itself
   wrote is constructed. The text is given as a [string_view](../../core/aliases.md), which every text converts to: a
   string or a piece of one, a `std::string`, a `char*` or a `const char*` up to its NUL.
2. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (1), so an
   array never decays to a pointer read to its NUL.
3. The same encryption: a copy of the handle. A move is this copy.
4. Deleted: `jose::jwe(nullptr)` does not compile, nor does `jose::jwe(0)`, which would otherwise reach the text's
   view.

## Parameters

| Parameter | Description |
|---|---|
| `compact` | a JWE, compact |
| `other` | another jwe |

## Complexity

- (1–2) Linear in the length of the text.
- (3) Constant.

## Exceptions

- (1–2) `bad_expected_access<crypto::error>` with [parse](parse.md)'s error for a text that does not read.
- (3) None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::jose::jwk::generate(crypto::jose::algorithm::a256gcmkw);
    crypto::jose::jwe j(crypto::jose::jwe::encrypt(string("payload").as_span(), key));
    println("{}", string(j.decrypt(key).value()));
}
```

Output:

```text
payload
```

## See also

- [parse](parse.md): the text that may not read, as an expected
- [sgcl::crypto::jose::jwe](README.md)
