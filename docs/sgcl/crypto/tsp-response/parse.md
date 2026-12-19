[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [response](README.md)

# sgcl::crypto::tsp::response::parse

```cpp
[[nodiscard]]
static expected<response, error> parse(span<const byte> der) noexcept;                            // (1)
[[nodiscard]]
static expected<response, error> parse(const req::declares<family::bytes> auto& der) noexcept;    // (2)
template<class B, class E> requires req::declares<B, family::bytes>
[[nodiscard]]
static expected<response, error> parse(const expected<B, E>& der);                                // (3)
```

A TimeStampResp read (DER or BER): its PKIStatusInfo and its token when there is one; nothing is verified.

1. The response as a `span` of bytes (a `std::vector<byte>`, a buffer of the program's): copied once, at the call,
   into a managed buffer of its length, since what the parse reads are views of the bytes.
2. The response as an object of the [bytes](../../core/family/bytes.md) family, which keeps its bytes with their
   owner (a `vector<byte>`, a `string`, a `slice<const byte>`): read where it lies, no copy.
3. An [expected](../../core/expected/README.md) of such an object, passed whole (`parse(io::read_file(p))`), taken
   as its value: read as the object of (2) is, with no `*` at the call; without a value, `bad_expected_access<E>`
   with the error's message.

## Parameters

| Parameter | Description |
|---|---|
| `der` | the response's bytes, as received |

## Return value

The response, or a [crypto::error](../error/README.md): `errc::malformed` for bytes that do not read, and the token's errors.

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
    // a TSA of its own: a CA and a time-stamping certificate it issued
    auto ca_key = crypto::p256::private_key::generate();
    auto ca = crypto::x509::create_certificate({.common_name = "Test CA", .is_ca = true},
                                               ca_key).value();
    auto tsa_key = crypto::p256::private_key::generate();
    auto tsa = crypto::x509::create_certificate(
        {.common_name = "Test TSA",
         .ext_key_usages = {crypto::x509::ext_key_usage::time_stamping},
         .critical_ext_key_usage = true},
        tsa_key.public_key().to_pkix_der(), ca, ca_key).value();
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    crypto::tsp::request req(string("contract.pdf bytes").as_span());
    auto der = crypto::tsp::respond(req.to_der(), tsa, tsa_key,
                                    {.policy = "1.3.6.1.4.1.99999.1"}).value();
    auto token = crypto::tsp::response::parse(der)->verify(req, {.chain = {.roots = roots}});
    auto resp = crypto::tsp::response::parse(der);
    println("{}", resp->status() == crypto::tsp::status::granted);
}
```

Output:

```text
true
```

## See also

- [verify](verify.md)
- [sgcl::crypto::tsp::response](README.md)
