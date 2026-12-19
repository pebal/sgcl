[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::process_engine_id

```cpp
vector<byte> process_engine_id();
```

The process's SNMP engine id (RFC 3411 §5): `80 01 06 DF` — the first bit set and the SGCL Project's IANA enterprise
number 67295 — then format 5 and 8 random bytes, made once for the process. A trap's sender engine when
[notify_options](notify_options.md)`::engine_id` names none. A long-lived agent sets its own `engine_id` and keeps its
`engine_boots`.

## Parameters

None.

## Return value

The 13 bytes.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    println("{} {}", net::snmp::process_engine_id().size(),
            net::snmp::process_engine_id() == net::snmp::process_engine_id());
}
```

Output:

```text
13 true
```

## See also

- [notify, async_notify](notify.md)
- [snmp](README.md)
