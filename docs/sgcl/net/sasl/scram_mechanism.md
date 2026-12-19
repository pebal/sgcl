[sgcl](../../README.md) › [net](../README.md) › [sasl](README.md)

# sgcl::net::sasl::scram_mechanism

```cpp
string scram_mechanism(scram_hash h, bool plus) noexcept;
```

The name of a SCRAM mechanism as SASL registers it: `"SCRAM-SHA-1"`, `"SCRAM-SHA-256"`, with `"-PLUS"` for one bound
to the channel.

## Parameters

| Parameter | Description |
|---|---|
| `h` | the hash |
| `plus` | bound to the channel |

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
    println("{}", net::sasl::scram_mechanism(net::sasl::scram_hash::sha256, true));
}
```

Output:

```text
SCRAM-SHA-256-PLUS
```

## See also

- [scram_client::mechanism](scram_client/mechanism.md)
- [sasl](README.md)
