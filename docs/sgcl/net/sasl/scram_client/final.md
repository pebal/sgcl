[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_client](README.md)

# sgcl::net::sasl::scram_client::final

```cpp
expected<crypto::secret_text, io::error> final(string_view server_first);
```

The client-final message to the server's first message: the GS2 header and the channel's data in base64 (`c=`),
the nonce the server extended (`r=`), and the proof (`p=`) — ClientKey XOR HMAC(StoredKey, AuthMessage), the
keys derived from the password by PBKDF2 with the server's salt and iterations. The server's signature to expect
is kept for [verify](verify.md). The password is zeroed when it returns, whatever it answers: a refusal's way out
zeroes it as the message's does.

The message is a [crypto::secret_text](../../../crypto/secret_text/README.md): the proof, with the StoredKey a server
keeps, gives the ClientKey, which logs in as the user wherever those keys are kept. The proof is computed into storage
that zeroes itself, and the message written once, at its final size, into the storage the result holds, zeroed when
the program lets the result go. A program reads it where it sends it, through `as_string_view()` (or `as_span()` for
its bytes), into the protocol's base64 or straight onto the wire, and keeps no `string` of it; `{}` of a `secret_text`
prints `[REDACTED]`, so `println` takes `as_string_view()`.

## Parameters

| Parameter | Description |
|---|---|
| `server_first` | the server-first message, as the protocol's base64 gave it decoded |

## Return value

The message, a `crypto::secret_text`. Or `net::errc::sasl_failed`: a server-first that asks for an extension (`m=`) or
refuses (`e=`), one without `r`, `s` and `i`, a nonce that does not extend the client's, a salt that is not base64, an
iteration count that is not 1 to 2³²−1 or is past the options' `max_iterations` (1 000 000 by default; refused before
any hashing); a user or password SASLprep refused; a call out of its turn. `io::errc::closed` after [close](close.md).

## Complexity

The PBKDF2 of the iterations, at most `max_iterations`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    // RFC 7677 §3's exchange, its nonce fixed
    net::sasl::scram_client::options o;
    o.nonce = "rOprNGfwEbeRWgbNEkqO";
    net::sasl::scram_client c(net::sasl::scram_hash::sha256, "user", "pencil", o);
    println("{}", c.first());
    auto final_message = c.final("r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,"
                                 "s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096");
    println("{}", final_message->as_string_view());   // a crypto::secret_text: read where used
    println("{}", c.verify("v=6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4=").has_value());
}
```

Output:

```text
n,,n=user,r=rOprNGfwEbeRWgbNEkqO
c=biws,r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,p=dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ=
true
```

## See also

- [verify](verify.md)
- [first](first.md)
- [scram_client](README.md)
