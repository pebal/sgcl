[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_client](README.md)

# sgcl::net::sasl::scram_client::mechanism

```cpp
string mechanism() const noexcept;
```

The mechanism's name as the protocol asks for it: `"SCRAM-SHA-1"` or `"SCRAM-SHA-256"`, with `"-PLUS"` when the
options bind the exchange to the channel.

## Parameters

None.

## Return value

The name.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    net::sasl::scram_client::options o;
    o.binding = net::sasl::channel_binding::tls_exporter;
    o.binding_data = vector<byte>(32);
    println("{}", net::sasl::scram_client(net::sasl::scram_hash::sha1, "u", "p").mechanism());
    println("{}", net::sasl::scram_client(net::sasl::scram_hash::sha256, "u", "p", o).mechanism());
}
```

Output:

```text
SCRAM-SHA-1
SCRAM-SHA-256-PLUS
```

## See also

- [scram_mechanism](../scram_mechanism.md)
- [scram_client](README.md)
