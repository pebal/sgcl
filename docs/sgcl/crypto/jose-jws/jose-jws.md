[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jws](README.md)

# sgcl::crypto::jose::jws::jws

```cpp
explicit jws(string_view text);         // (1)
template<size_t N>
explicit jws(const char (&text)[N]);    // (2)
jws(const jws& other) noexcept;         // (3)
jws(std::nullptr_t) = delete;           // (4)
```

1. The signature of a text the program spells: [parse](parse.md)'s value. Input is parsed; a text the program itself
   wrote is constructed. The text is given as a [string_view](../../core/aliases.md), which every text converts to: a
   string or a piece of one, a `std::string`, a `char*` or a `const char*` up to its NUL.
2. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (1), so an
   array never decays to a pointer read to its NUL.
3. The same signature: a copy of the handle. A move is this copy.
4. Deleted: `jose::jws(nullptr)` does not compile, nor does `jose::jws(0)`, which would otherwise reach the text's
   view.

## Parameters

| Parameter | Description |
|---|---|
| `text` | a JWS, compact or JSON |
| `other` | another jws |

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
    auto key = crypto::jose::jwk::generate(crypto::jose::algorithm::es256);
    crypto::jose::jws j(crypto::jose::jws::sign(string("payload").as_span(), key));
    println("{}", string(j.verify(key).value()));
}
```

Output:

```text
payload
```

## See also

- [parse](parse.md): the text that may not read, as an expected
- [sgcl::crypto::jose::jws](README.md)
