[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_client](README.md)

# sgcl::net::sasl::scram_client::close

```cpp
void close() noexcept;
```

Ends the exchange where the program leaves it before [final](final.md) (the protocol's error, a server that answered
`NO`, an abort): the prepared password, kept in a [crypto::secret_text](../../../crypto/secret_text/README.md) of the
exchange's state since the constructor, is zeroed now, for every copy of the handle (they share one state). Then
[final](final.md) and [verify](verify.md) answer `io::errc::closed`; [first](first.md) gives its message as before,
which holds no secret. A second `close()` does nothing. final() zeroes the password itself when it returns, whatever
it answers, so an exchange that reached final() needs no close(). An exchange let go of before final() without
close() keeps the password until the collector's sweep of its state, which zeroes it.

One exchange runs on one thread: a `close()` beside another call of the same exchange on another thread is a race, as
two calls of final() are.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the length of the password.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    net::sasl::scram_client::options o;
    o.nonce = "rOprNGfwEbeRWgbNEkqO";
    net::sasl::scram_client c(net::sasl::scram_hash::sha256, "user", "pencil", o);
    println("{}", c.first());
    c.close();  // the server said NO: the password zeroed now
    auto f = c.final("r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,"
                     "s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096");
    println("{}", f.error().code() == io::errc::closed);
    println("{}", f.error().message());
}
```

Output:

```text
n,,n=user,r=rOprNGfwEbeRWgbNEkqO
true
SCRAM the exchange is closed: stream closed
```

## See also

- [final](final.md): zeroes the password when it returns
- [scram_client](README.md)
