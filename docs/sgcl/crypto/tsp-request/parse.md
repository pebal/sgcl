[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [request](README.md)

# sgcl::crypto::tsp::request::parse

```cpp
[[nodiscard]]
static expected<request, error> parse(span<const byte> der) noexcept;                            // (1)
[[nodiscard]]
static expected<request, error> parse(const req::declares<family::bytes> auto& der) noexcept;    // (2)
template<class B, class E> requires req::declares<B, family::bytes>
[[nodiscard]]
static expected<request, error> parse(const expected<B, E>& der);                                // (3)
```

A TimeStampReq read (DER): its version, imprint, policy, nonce, certReq and whether it has extensions (which a TSA of
the module rejects).

1. The request as a `span` of bytes (a `std::vector<byte>`, a buffer of the program's): copied once, at the call,
   into a managed buffer of its length, since what the parse reads are views of the bytes.
2. The request as an object of the [bytes](../../core/family/bytes.md) family, which keeps its bytes with their
   owner (a `vector<byte>`, a `string`, a `slice<const byte>`): read where it lies, no copy.
3. An [expected](../../core/expected/README.md) of such an object, passed whole (`parse(io::read_file(p))`), taken
   as its value: read as the object of (2) is, with no `*` at the call; without a value, `bad_expected_access<E>`
   with the error's message.

## Parameters

| Parameter | Description |
|---|---|
| `der` | the request's bytes |

## Return value

The request, or a [crypto::error](../error/README.md): `errc::malformed` for bytes that do not read, `errc::unsupported` for an imprint of a hash the module does not have.

## Complexity

Linear in the size of the bytes.

## Exceptions

- (1–2) None.
- (3) `bad_expected_access<E>` with the error's message when `der` holds no value.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::tsp::request mine(string("data").as_span(), {.policy = "1.3.6.1.4.1.99999.1"});
    auto req = crypto::tsp::request::parse(mine.to_der());
    println("{}", req->policy());
}
```

Output:

```text
1.3.6.1.4.1.99999.1
```

## See also

- [to_der](to_der.md)
- [sgcl::crypto::tsp::request](README.md)
