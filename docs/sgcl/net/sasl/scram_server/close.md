[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_server](README.md)

# sgcl::net::sasl::scram_server::close

```cpp
void close() noexcept;
```

Ends the exchange where the server leaves it between [first](first.md) and [final](final.md) (a client's `*`, a
message that does not decode, the connection's end): the user's StoredKey and ServerKey, which first() moved into
plain memory of the exchange's own, are zeroed and dropped now, for every copy of the handle (they share one state).
Then first() and final() answer `io::errc::closed`. A second `close()` does nothing. final() drops the keys itself
when it answers, so an exchange that reached final() needs no close(). An exchange let go of between first() and
final() without close() keeps the keys until the collector finds it dead, which zeroes them.

One exchange runs on one thread: a `close()` beside another call of the same exchange on another thread is a race.

## Parameters

None.

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    vector<byte> salt = encoding::base64::standard.decode("W22ZaJ0SNY7soEsUEjb6gQ==").value();
    auto h = net::sasl::scram_hash::sha256;
    net::sasl::scram_server::options o;
    o.nonce = "%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0";
    net::sasl::scram_server srv(h, [salt, h](const string&) {
        return optional(net::sasl::scram_credentials::derive("pencil", h, salt, 4096));
    }, o);
    println("{}", *srv.first("n,,n=user,r=rOprNGfwEbeRWgbNEkqO"));
    srv.close();  // the client sent "*": the user's keys zeroed now
    auto f = srv.final("c=biws,r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,"
                       "p=dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ=");
    println("{}", f.error().code() == io::errc::closed);
}
```

Output:

```text
r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096
true
```

## See also

- [final](final.md): drops the keys when it answers
- [scram_server](README.md)
