[sgcl](../README.md) › [sim](README.md)

# sgcl::sim::machine_options

```cpp
#include <sgcl/sim/options.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    struct machine_options {
        optional<net::ip_address> address;
        optional<io::simulated_disk::options> disk;
        vector<pair<string, string>> environment;
        string hostname;
        vector<io::user> users;
        vector<io::group> groups;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What a [machine](machine/README.md) is made with beyond its name ([world::add_machine](world/add_machine.md)). A
plain struct, its fields set by name.

A machine has accounts of its own: in a run, on its thread, io's functions of users and groups answer them and never
the system's database or the ids of the process running the test, so a seed answers alike on every host and under
every account. Each account's home (an absolute path) is a directory of the machine's disk from the start, the
account's own (0755, root's 0700), the directories above it root's: a listing of `/` shows `home` and `root` for the
default accounts. A home that is there already stays as it is: `/tmp` is root's, and a home two accounts share is
the first's of `users` (root, beside them, comes last). The files and directories the machine's tasks make belong to
the first account; the disk keeps the owner through a crash as it keeps the file. A machine's account has no
supplementary groups: [group_ids](../io/group_ids.md) answers its primary group alone.

## Member objects

| Member | Description |
|---|---|
| `address` | its host's address; none: the next 10.0.0.N |
| `disk` | its disk's [options](../io/simulated_disk-options.md); none: the run's `options::disk` |
| `environment` | what `io::getenv` reads on the machine; empty by default; `HOME`, `LOGNAME` and `USER` are the first account's where it does not name them |
| `hostname` | what `io::hostname` answers on the machine, and the host name the library takes there where it reads one (an SMTP client's EHLO, an SMTP or POP3 server's greeting, an SNMP agent's sysName, an mDNS responder's name, the resolver's search list, `%l` and `%L` of an ssh configuration, a maildir's unique names); empty: the machine's name |
| `users` | its [accounts](../io/user.md), which io's [current_user](../io/current_user.md), [lookup_user](../io/lookup_user.md), [uid](../io/uid.md), [euid](../io/euid.md), [gid](../io/gid.md) and [egid](../io/egid.md) answer on the machine; its tasks run as the first; root (0, 0, `/root`) is beside them unless one has the id 0 or the name `root`; empty: one account, `sim`, 1000:1000, `/home/sim`, `/bin/sh`, the same on every host |
| `groups` | its [groups](../io/group.md), which [lookup_group](../io/lookup_group.md) answers; root's (0) is beside them unless one has the id 0 or the name `root`; empty: one group an account, of its gid and named after it (the first account of a gid names it) |

## Complexity

Lookups scan the machine's accounts, linear in their number; [world::add_machine](world/add_machine.md) checks them
once, in O(n log n), and refuses an empty name, a NUL in a name, home or shell, the id `uint32_t(-1)`, two accounts
or two groups of one name or one id, a home that is no clean path (`.` or `..` in it, a separator doubled or at its
end) and a home the disk cannot make (a name longer than 255 bytes, the whole longer than 4096).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> show(sim::world w) {
    auto m = w.add_machine("db", {.environment = {{"ROLE", "primary"}}, .hostname = "db.internal"});
    auto role = co_await m.run([]() -> async::task<string> {
        co_return io::getenv("ROLE").value_or("none") + " on " + *io::hostname();
    }());
    println("{}", role);
    io::user ann{.uid = 501, .gid = 20, .name = "ann", .home = "/Users/ann"};
    auto build = w.add_machine("build", {.users = {ann}});
    for (const auto& on : {m, build}) {
        co_await on.run([]() -> async::task<> {
            println("{} {} {}", io::current_user()->name, io::uid(), *io::home_dir());
            co_return;
        }());
    }
}

int main() {
    sim::run(1, show);
}
```

Output:

```text
primary on db.internal
sim 1000 /home/sim
ann 501 /Users/ann
```

## See also

- [world::add_machine](world/add_machine.md)
- [io::user](../io/user.md), [io::group](../io/group.md)
- [sgcl::sim](README.md)
