[sgcl](../../README.md) › [net](../README.md) › sasl

# sgcl::net::sasl

```cpp
#include <sgcl/net/sasl.h>   // namespace sgcl::net::sasl
```

SASL's SCRAM (RFC 5802, RFC 7677): SCRAM-SHA-1 and SCRAM-SHA-256, the client's side and the server's, with channel
binding to the TLS connection under them (the -PLUS mechanisms: tls-exporter, RFC 9266, or tls-server-end-point,
RFC 5929). The password never crosses the wire, a server keeps only what it needs to check a proof
([scram_credentials](scram_credentials/README.md): a salt, the iterations, StoredKey and ServerKey), and each side
proves to the other that it knows the password — so that a client knows it reached the server that has it, and,
bound to the channel, that no one terminated TLS between them. The mail protocols of the module use these:
[imap](../imap/README.md), [pop3](../pop3/README.md) and [smtp](../smtp/README.md) clients choose SCRAM first when
the server offers it, and their servers offer it with stored credentials; PostgreSQL and MongoDB authenticate so.
Go's standard library has no SCRAM.

## The rules

1. The messages are SCRAM's own, without the base64 the protocols put around them; each object is one exchange,
   its steps in their order.
2. Users and passwords are SASLprep'd (RFC 4013: the spaces mapped, NFKC, the prohibited refused), without its
   bidirectional check. A password is taken as a view, read where it is given (a
   [crypto::secret_text](../../crypto/secret_text/README.md)'s `as_string_view()`, a literal), and its prepared form
   lies in storage that zeroes itself; a password past ASCII passes on its way through the buffers of the
   normalization, which are not zeroed. The client-final message, whose proof with a server's StoredKey gives the
   ClientKey, is a [crypto::secret_text](../../crypto/secret_text/README.md) built in such storage
   ([scram_client::final](scram_client/final.md)), read through `as_string_view()` where it is sent; a server decodes
   the proof into such storage too.
3. The client refuses a server-final whose signature is not the one: a server that does not know the password.
4. A server answers a user it does not know as one it knows, with a salt derived from the name; the proof never
   verifies, and nothing tells the client which users there are. Proofs and signatures are compared in constant
   time.
5. A client over TLS that binds no channel says so (`y`); a server that offered -PLUS refuses it as a downgrade.

## Functions

| Function | Header | Description |
|---|---|---|
| [channel_binding_data](channel_binding_data.md) | `sasl.h` | the data that binds an exchange to a TLS connection |
| [scram_mechanism](scram_mechanism.md) | `sasl.h` | the name of a mechanism: `"SCRAM-SHA-256-PLUS"` |

## Classes

| Class | Header | Description |
|---|---|---|
| [scram_client](scram_client/README.md) | `sasl.h` | the client's side of an exchange |
| [scram_client::options](scram_client-options.md) | `sasl.h` | the authzid, the channel's binding, the nonce of a client |
| [scram_credentials](scram_credentials/README.md) | `sasl.h` | what a server keeps of a password |
| [scram_server](scram_server/README.md) | `sasl.h` | the server's side of an exchange |
| [scram_server::options](scram_server-options.md) | `sasl.h` | the channel's data, the -PLUS offered, the nonce of a server |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [channel_binding](channel_binding.md) | `sasl.h` | what an exchange is bound to: none, tls-exporter, tls-server-end-point |
| [scram_hash](scram_hash.md) | `sasl.h` | SHA-1 or SHA-256 |

## See also

- [tls::export_keying_material](../tls/export_keying_material.md)
- [imap::mechanism](../imap/mechanism.md), [pop3::mechanism](../pop3/mechanism.md), [smtp::options](../smtp/options.md)
- RFC 5802, RFC 7677, RFC 5803, RFC 5929, RFC 9266; `tests/net/sasl.cpp` (the RFCs' exchanges byte for byte)
