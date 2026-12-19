[sgcl](../../README.md) › [sim](../README.md) › [world](README.md)

# sgcl::sim::world::add_machine

```cpp
machine add_machine(const string& name);                              // (1)
machine add_machine(const string& name, const machine_options& o);    // (2)
```

Adds a [machine](../machine/README.md) to the run: a host of the run's network with the name
(and the next address 10.0.0.N, or [machine_options](../machine_options.md)`::address`), a disk of its own (the
run's `options::disk`, or the options'), an environment and accounts (the options' `users` and `groups`, or the
default account `sim`; root's beside them), each account's home made on the disk. The name is the host's name (what a
lookup finds) and the machine's hostname unless the options give another.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the machine's name: a host's, unique in the run |
| `o` | (2) its address, disk, environment, hostname, accounts and groups |

## Return value

The machine.

## Complexity

Linear in the options' environment and accounts, O(n log n) in the accounts and the groups for their check.

## Exceptions

- `std::invalid_argument` for a name taken or empty, or an address taken or not a host's (loopback, unspecified,
  multicast); for an account or a group no lookup could find or two that one name or id would answer: an empty name,
  a NUL in a name, a home or a shell, the id `uint32_t(-1)`, two accounts or two groups of one name or one id, a home
  that is no clean path (`.` or `..` in it, a separator doubled or at its end), a home the disk cannot make (a name
  longer than 255 bytes, the whole longer than 4096).
- `std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    sim::run(1, [](sim::world w) -> async::task<> {
        auto db = w.add_machine("db");
        auto web = w.add_machine("web", {.address = net::ip_address("10.0.5.5")});
        println("{} {}", db.name(), db.host().address().to_string());
        println("{} {}", web.name(), web.host().address().to_string());
        co_return;
    });
}
```

Output:

```text
db 10.0.0.2
web 10.0.5.5
```

## See also

- [sgcl::sim::world](README.md)
