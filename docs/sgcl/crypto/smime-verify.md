[sgcl](../README.md) › [crypto](README.md) › [smime](smime.md)

# sgcl::crypto::smime::verify

```cpp
[[nodiscard]] expected<cms::verified, error> verify(span<const byte> message,
                                                    const cms::verify_options& o) noexcept;
```

A signed entity verified: a `multipart/signed` — its first part's bytes as they stand, line ends made CRLF,
verified against the detached SignedData of its second ([cms::verify_detached](cms-verify_detached.md)) — or an
`application/pkcs7-mime` of signed-data ([cms::verify](cms-verify.md)). The message may be a whole mail whose top
entity is signed, or a part of one.

The parts are found as RFC 2045, RFC 2046 and RFC 1847 have them, so that the entity verified is the one a mail
program shows: the boundary is the `boundary` parameter of the Content-Type as RFC 2045 reads parameters — a quoted
value skipped whole (`protocol="x;boundary=y"` names no boundary), comments passed over — of 1 to 70 characters; a
delimiter is a whole line (RFC 2046 §5.1.1): `--` and the boundary, `--` more for the last, then only white space to
the line's end, and a line of the signed part that only begins with it is text; the signed part and the signature
are the two parts, the second ended by the closing delimiter. A Content-Type or Content-Transfer-Encoding given twice
in the message's entity or in its signature part (white space before the colon counted), a boundary given twice or
beside its RFC 2231 form, a third part, and a Content-Type whose parameters do not read are `errc::malformed`: one
reader takes the first, another the last, and the two would verify different entities.

## How it works

A message whose lines already end in CRLF is read where it lies; one with a bare LF is made canonical in one copy
first. The signature's base64 is decoded straight into its DER, the white space between its characters skipped
through a small buffer on the stack, and the signed part is verified where it lies; the entity is copied once, into
the result's content.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the signed entity's bytes |
| `o` | the signer's chain's options ([cms::verify_options](cms-verify_options.md)) |

## Return value

The [cms::verified](cms-verified.md): its content the signed entity; or an error: `errc::malformed` for an entity that is neither, or whose header fields or parts do not read as above, the errors of [cms::verify](cms-verify.md) otherwise.

## Complexity

Linear in the length of the message, and one signature and chain verified.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/crypto/smime.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a CA and a leaf of S/MIME it issued (a program reads its own from files or a .p12)
    auto ca_key = crypto::p256::private_key::generate();
    crypto::x509::certificate_template ct;
    ct.common_name = "Example CA";
    ct.is_ca = true;
    auto ca = crypto::x509::create_certificate(ct, ca_key).value();
    auto key = crypto::p256::private_key::generate();
    crypto::x509::certificate_template lt;
    lt.common_name = "alice";
    lt.email_addresses = {"alice@example.test"};
    lt.ext_key_usages = {crypto::x509::ext_key_usage::email_protection};
    auto alice = crypto::x509::create_certificate(lt, key.public_key().to_pkix_der(), ca,
                                                  ca_key).value();
    crypto::cms::verify_options trust;
    trust.chain.roots = crypto::x509::certificate_pool();
    trust.chain.roots->add(ca);
    // a MIME entity: header fields, an empty line, the body
    const string entity = "Content-Type: text/plain; charset=utf-8\r\n\r\nThe plan is ready.\r\n";
    auto signed_ = crypto::smime::sign(entity.as_span(), alice, key).value();
    auto tampered = signed_;
    std::string_view text(reinterpret_cast<const char*>(tampered.data()), tampered.size());
    tampered[text.find("ready")] = byte('R');
    println("{} {}", bool(crypto::smime::verify(signed_, trust)),
            bool(crypto::smime::verify(tampered, trust)));
}
```

Output:

```text
true false
```

## See also

- [sign](smime-sign.md)
- [sgcl::crypto::smime](smime.md)
