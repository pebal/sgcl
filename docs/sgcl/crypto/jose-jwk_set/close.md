[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jwk_set](README.md)

# sgcl::crypto::jose::jwk_set::close

```cpp
void close() noexcept;
```

Ends the work of every key of the set: each key closed as its own [jwk::close](../jose-jwk/close.md) closes it, its
key zeroed and freed at once, or by the last use running on another thread as it ends; `close()` never waits. A key
is a handle shared by its copies, so the keys are closed for every copy of the set and for every key taken out of it
([operator[]](operator_at.md), [keys](keys.md), [find](find.md)). A second call does nothing.

After it a verification against the set ([jws::verify](../jose-jws/verify.md), [jwt::verify](../jose-jwt/verify.md))
passes the closed keys over and answers [errc::closed](../errc.md) where one of them could have been the one, a
decryption ([jwe::decrypt](../jose-jwe/decrypt.md)) answers it, [to_private_json](to_private_json.md) throws
`std::logic_error`, and so does [to_json](to_json.md) when the set holds a key other than an oct key (the oct keys,
having no public form, are left out of it in any case). The set keeps its keys' public facts: [size](size.md),
[find](find.md) by `kid` and each key's `kid`, `alg`, `use` and parameters answer as before.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the keys, each closed as [jwk::close](../jose-jwk/close.md) closes one.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto current = crypto::jose::jwk::generate(crypto::jose::algorithm::es256, {.kid = "2026-11"});
    crypto::jose::jwk_set keys{current};
    auto token = crypto::jose::jws::sign(string("hello").as_span(), current);

    keys.close();
    println("{}", crypto::jose::jws::verify(token, keys).error().code() == crypto::errc::closed);
    println("{} {}", current.is_private(), keys.find("2026-11").has_value());
    try {
        auto json = keys.to_private_json();
    } catch (const std::exception& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
true
false true
sgcl::crypto::jose::jwk::to_private_json: the key is closed
```

## See also

- [jwk::close](../jose-jwk/close.md): one key
- [sgcl::crypto::jose::jwk_set](README.md)
