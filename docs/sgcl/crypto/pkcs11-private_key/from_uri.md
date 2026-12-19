[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [private_key](README.md)

# sgcl::crypto::pkcs11::private_key::from_uri

```cpp
[[nodiscard]] static expected<private_key, error> from_uri(const module& m, string_view uri,         // (1)
                                                           span<const byte> pin) noexcept;
[[nodiscard]] static expected<private_key, error> from_uri(string_view uri, span<const byte> pin,    // (2)
                                                           const uri_options& o = {}) noexcept;
```

The key an RFC 7512 URI names, as OpenSSL, GnuTLS, p11-kit and systemd name one:
`pkcs11:token=signing;object=invoices;type=private`. The token of `token` opened, the user logged in with `pin` when it
is not empty, the private key of `object` (its label) and `id` (percent-encoded bytes) found. A session opened on a slot
becomes the key's only when its key is found: one whose login is refused, which holds no such key or two of them, is
closed at once, before the next slot's is opened or the error returns, never left open or logged in. The other
attributes of the URI (manufacturer, model, serial, library-*, slot-*, module-name, pin-value, pin-source) are not used
to choose: they are checked as the RFC's rules below say, and their text is never copied, so a `pin-value` in a URI
leaves no copy of the PIN. The PIN comes only from `pin`, never from the URI.

The URI is read by RFC 7512's rules (§2.3, §2.4). One that breaks them is `errc::malformed`, the message "a PKCS #11
URI that does not read: " and the reason:

- an attribute of the path given twice;
- a query attribute the RFC defines given twice: `pin-source`, `pin-value`, `module-name`, `module-path`;
- a `type` other than `public`, `private`, `cert`, `secret-key` or `data`;
- a `slot-id` that is not a number, a `library-version` that is not `M` or `M.N`;
- `pin-source` beside `pin-value`;
- an attribute without `=`;
- a percent-escape that is not two hex digits.

A vendor's query attribute may repeat. An empty `token`, `object` or `id` names the empty value: a token or an object
whose label is empty, an empty id. `%2F` in a value is `/`. An empty `module-path` is a `module-path` given, never
none: (1) refuses it beside its module, (2) as a path that is not absolute.

1. In the module `m` the program loaded, the form to prefer: the program names the library it runs, and the URI only the
   token, the object, the id and the type. A URI with a `module-path`, an empty one among them, is `errc::malformed`,
   refused rather than passed over: the program has named the library already.
2. In the module the URI's `?module-path=` names (`…;object=invoices?module-path=/usr/lib/softhsm/libsofthsm2.so`),
   loaded and run in this process, only when `o.allow_module_path` is set ([uri_options](../pkcs11-uri_options.md)): a
   URI from outside would otherwise choose the code the program runs. Without the option such a URI is
   `errc::unsupported`, the message naming `uri_options::allow_module_path`, and nothing is loaded; a URI without a
   `module-path` is `errc::malformed`, since this form has no module of its own. With the option the `module-path` is
   taken as it is, never searched for: one that is not an absolute path (an empty one among them), or that holds a NUL
   (a `%00` decoded), is `errc::malformed`, by design, and the library is loaded by that path alone, never through the
   dynamic loader's search of a bare name or a join to the working directory.

Not caught, in both forms: a URI without `token` gives `pin` to every slot's token in turn, until one holds the key;
with `token`, to the first slot whose token's label matches, and a label is not unique (the URI's serial,
manufacturer and model are not compared), so another token of the same label, a USB token plugged in, is given the
PIN. It matters once a token the program does not control can sit in one of the module's slots; lifting it would take
refusing a URI without `token` and matching the token by serial and model where the URI gives them.

## Parameters

| Parameter | Description |
|---|---|
| `m` | the module the key is looked up in ([module](../pkcs11-module/README.md)) |
| `uri` | the URI |
| `pin` | the user's PIN; empty: no login |
| `o` | whether the URI's `module-path` is honoured; not by default ([uri_options](../pkcs11-uri_options.md)) |

## Return value

The key, or a [crypto::error](../error/README.md): `errc::malformed` for a URI that does not read by RFC 7512's rules,
and (1) for one with a `module-path`, (2) for one without or, with `o.allow_module_path`, for a `module-path` that is
not absolute or holds a NUL; `errc::unsupported` for a `type` other than `private`, and (2) for a `module-path` without
`o.allow_module_path`; `errc::not_found` for no such key; `errc::invalid_key` for two keys the URI names; and the errors
of [module::slots](../pkcs11-module/slots.md), [module::open](../pkcs11-module/open.md),
[session::login](../pkcs11-session/login.md) and [session::key](../pkcs11-session/key.md), (2) also of
[module::load](../pkcs11-module/load.md).

## Complexity

Linear in the number of slots and objects; (2) the module's loading besides.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    session->login(crypto::secret_text("1234").as_span());
    session->generate(crypto::x509::key_kind::p256, {.label = "invoices"});

    auto key = crypto::pkcs11::private_key::from_uri(hsm, "pkcs11:token=signing;object=invoices",
                                                     crypto::secret_text("1234").as_span());
    println("{}", key->label());

    // a URI that names the library to load, refused by default
    auto named = crypto::pkcs11::private_key::from_uri(
        "pkcs11:token=signing;object=invoices?module-path=/usr/local/lib/softhsm/libsofthsm2.so",
        crypto::secret_text("1234").as_span());
    println("{}", named.error().message());
}
```

Output:

```text
invoices
sgcl::crypto::pkcs11: a PKCS #11 URI's module-path loads and runs the library it names: refused unless uri_options::allow_module_path
```

## See also

- [uri_options](../pkcs11-uri_options.md): the `module-path` of (2)
- [module::load](../pkcs11-module/load.md): the module of (1)
- [session::key](../pkcs11-session/key.md)
- [sgcl::crypto::pkcs11::private_key](README.md)
