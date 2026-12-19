[sgcl](../README.md) › sim

# sgcl::sim

```cpp
#include <sgcl/sim.h>   // namespace sgcl::sim; a test build only: link sgcl_sim
```

`sgcl::sim` is a test build only. It runs a program's async code in a world where four things come from one seed:
the order of the tasks, the time, the network and the disk. The code under test is not changed: it calls
`io::open`, `net::tcp::connect`, `async::sleep` and `crypto::random` as in production, and those calls are routed to
the world, which runs every task on one thread, picks the next one with a draw of the seed, jumps the clock to the next
timer, and injects faults at the library's [buggify](../core/buggify.md) points (a short read, a refused connect, a
late timer, an `EIO` from the disk). A failure found at seed 37 is replayed exactly by running seed 37 again, and
[explore](explore.md) runs thousands of seeds, in this process or in several, and cuts the faults of a failure down
to the ones it needs.

FoundationDB and TigerBeetle each have a simulator of this kind inside; Antithesis sells one as a service; Rust's
turmoil simulates the network alone, through types of its own the code must use; Go's `testing/synctest` has the
time alone. Here the devices are the library's own: the [simulated network](../net/simulated_network/README.md), the
[simulated disk](../io/simulated_disk/README.md) and the clock, usable on their own in any build, and the world that
orders everything is a variant of the library, `sgcl_sim`, built with `SGCL_SIMULATION=1`, which the link-time tag
tells apart from the library every other program links: a production program cannot contain it.

A test is a function of a [world](world/README.md) that returns `async::task<>` (or
`async::task<expected<void, E>>`). It adds [machines](machine/README.md) — a host of the network, a disk and an
environment each — starts its program on them, crashes and restarts them, cuts the network, and checks what must
hold with [world::check](world/check.md). [run](run.md) runs one seed, [explore](explore.md) many.

## The rules

### Building

- `sgcl/sim.h` compiles only in a program built for the simulation variant: CMake's `-DSGCL_BUILD_SIMULATION=ON`
  builds `sgcl_sim` (static), and `target_link_libraries(test sgcl_sim)` gives the program `SGCL_SIMULATION=1`. A
  program linked with `sgcl` that includes it stops at an `#error`; an object of one variant linked with the other
  fails to link, the linker naming the undefined `sgcl_abi_v7_..._sim0` or `_sim1`
  ([config](../core/config.md)).
- Outside a run, `sgcl_sim` behaves as `sgcl`: its hooks are one load of a flag on paths that are out of line
  already, and [buggify](../core/buggify.md) is false.

### Determinism

- One thread runs the world: the one that called [run](run.md) (not a worker). The runtime is stopped for the run
  (`scheduler::stop`), and every task made ready, every timer and every job of the blocking pool goes to the world,
  which takes one step at a time: one task resumed to its next suspension, or one job run. The next step is a draw of
  the seed (`schedule::random`), the highest priority of PCT (`schedule::pct`), or the first made ready
  (`schedule::fifo`).
- The time is the world's: `clock::now()` starts at a constant and `time::now()` at
  [options](options.md)`::start`; when nothing is ready the time jumps to the earliest timer or delayed task, and a
  minute of timeouts is a handful of steps. Timers due at the same point fire in the order they were added.
- Every choice is a hash of the seed and of what it decides — a step by its number, a fault by its site and its hit,
  a datagram by its sender and its count, a disk's survivor by its entry — never an address, so suppressing one fault
  moves no other draw, which is what lets [explore](explore.md) shrink a failure.
- The program's chance is the seed's too, on the run's thread: `math::random()`, `crypto::random` (keys and nonces:
  reproducible inside a run only), `encoding::uuid`, `select`'s first case and `retry`'s jitter. Outside a run, and on
  a thread outside the run while it runs, they are the system's, and a draw there moves nothing of the run's.
- What stays outside: weak pointers, collector statistics and pointer values depend on the collector's timing, the
  program's own clock and entropy (`std::chrono::system_clock`, `std::random_device`) on the machine, and so does
  `io::pid()`. The library's own reads of the clock follow the run, and on the run's thread its reads of the process
  id and the host name too (an IMAP server's UIDVALIDITY and its maildir's unique names among them, and every name net
  sends of the host: an SMTP client's EHLO, an SMTP or POP3 server's greeting, an SNMP agent's sysName, an mDNS
  responder's name; on a thread outside the run they are the process's), but the maildir backend reads and writes its
  folders with the system's calls, not io's: on the real file system, not a machine's disk. The user's identity is
  the machine's on the run's thread, on every platform: `io::uid`, `euid`, `gid`, `egid`, `current_user`,
  `lookup_user`, `lookup_group` and `group_ids` answer the machine's [accounts](machine_options.md), and the `%i` and
  `%u` of an ssh configuration follow them; on a thread outside the run they are the process's. The system's keyring
  is none on the run's thread: `crypto::keyring::set`, `get` and `remove` answer `errc::unsupported` ("a simulated
  run has no keyring") once their names are checked, and reach nothing of the store of the account that started the
  run; a thread outside the run uses the system's keyring as any program does. A program whose behaviour depends on
  what stays outside is outside the guarantee; the same seed run twice ([options](options.md)`::check_determinism`, and
  [explore](explore.md)'s first seed and every hundredth, in one process or in each worker process) catches it. So
  does the order in which hash containers iterate, which follows the process's hash key: two processes iterate alike
  only under the same `SGCL_HASH_SEED`.
- Running seeds in other processes (`explore_options::workers`) needs the same hash key in every process for the
  same iteration orders: `explore` gives its workers `SGCL_HASH_SEED`, and a failure's replay line carries the key
  the seed ran under (the environment's, or the workers'); a failure of a process without one is replayed in a
  process whose key may differ.

### What leaves the world

- A real descriptor waited on (a pipe, a unix socket, the reactor), a child process, a pty, a serial port, a
  mapping, shared memory, `io::watch` of the real file system, an `io::dir_fs`, `chdir`, `io::move_to_trash` (refused
  with `std::errc::not_supported` as on any simulated disk): the run fails with
  `failure_kind::escape`.
- A thread that is not the run's never touches the run's state. A thread of the program (`std::thread`) that, while a
  run goes on, wakes a task (a send to a channel, a set of an event), arms a timer, submits a blocking job, registers
  `async::signals` or makes one of the calls above, and a destructor the collector runs that wakes a task of the run,
  submits a blocking job, registers signals or makes such a call, records that it left the world, and what it handed
  over (the wake, the timer, the job, the registration) is dropped. The run fails with `failure_kind::escape` at the
  next step it takes, so the failure's step and time are the run's at that step, not the moment the thread acted; the
  first such report is the one kept. A report that comes after the run's last step still fails the run; a thread that
  acted as the run was ending and had not recorded it when the run closed fails neither that run nor a later one. A
  timer a destructor the collector runs arms, and a task it wakes that is not the run's, are dropped without a
  failure.
- A thread's blocking form on the run's thread (`task.wait()`, a wait group's `wait()`, an executor's `run()`)
  would wait forever, since no other thread runs the world: the run fails with `failure_kind::blocking_wait` and the
  process ends, the seed printed. A blocking form of a channel, a promise or an event on that thread, and a step
  that never returns (a `std::mutex` held across an await, a system call that blocks), end it through the watchdog
  (`failure_kind::stuck`, after `options::step_wall_limit`).
- `io::stdout` and `io::stderr` are real and allowed: output feeds nothing back.

### Machines

- A machine is a host of the network, a disk, an environment and [accounts](machine_options.md).
  [machine::run](machine/run.md) puts a task on it, and every task it starts inherits it, and so do the blocking jobs,
  timers and signal registrations its tasks start, those one of their jobs starts included: they read its
  environment, host name and disk, a signal to it reaches them, and its crash stops them; the paths of io are the
  machine's, and on the run's thread `io::getenv`, `env`, `setenv`, `unsetenv`, `io::hostname` and the host name the
  library reads are too. So are, on the run's thread, [io::home_dir](../io/home_dir.md) (the machine's `HOME`, else
  the home of the account its tasks run as) and the directories under it, `io::runtime_dir` (the machine's
  `XDG_RUNTIME_DIR`, as on Linux), io's accounts (its tasks run as its first account, which owns the files they make;
  each account's home is made on its disk, so `/home` and `/root` appear in a listing of `/` for the default
  accounts), [net::interfaces](../net/interfaces.md) (one interface holding the machine's address) and the
  resolver's configuration (the machine's disk's `/etc/resolv.conf`, or none: the servers of the machine itself). On
  the run's thread the system's roots ([certificate_pool::system](../crypto/x509-certificate_pool/system.md), and a
  verification without roots of its own) are the machine's files, read at each use (`SSL_CERT_FILE` and
  `SSL_CERT_DIR` of its environment, else the bundles of `/etc/ssl` and `/etc/pki` on its disk): never the host's
  Keychain or the trust settings of the account running the test, never the process's roots, and nothing read there
  is kept for the process; a machine without them answers `errc::unsupported`. A thread outside the run, also while
  the run goes on, reads and writes the process's own environment and host name, and sees the process's home,
  accounts, interfaces and resolver configuration.
- [machine::crash](machine/crash.md) stops every task of the machine where it is, for good: no destructor, no code
  of it runs again, as a `kill -9` or a power loss; the network and the disk do what the crash's kind says. What the
  test holds and the program's globals stay: memory is shared by the machines of one process. A scenario keeps its
  state in its tasks, not in globals.
- The run ends with the test's task; everything else still running is abandoned. What a task of the run threw and
  nobody read fails the run (`failure_kind::unhandled`) when it is found on the run's thread while the run goes on.
  Let go of by the program itself anywhere else, on a thread that does not sweep, it goes to the program's handler of
  [on_unhandled](../async/on_unhandled.md): a task the program kept and drops after the run, one a thread of the
  program lets go of during it, one of an earlier run let go of during a later run. What the collector's sweep lets go
  of, at a time no seed replays, during the run or after it, reaches no handler, whatever held the task: the frame of
  an awaiter the run abandoned, any frame nothing reaches any more, or an object of the program the collector destroys
  while the task's frame lives on.

## Functions

| Function | Header | Description |
|---|---|---|
| [explore](explore.md) | `sim/explore.h` | many seeds, in this process or in processes: the first failure, shrunk and replayed |
| [init](init.md) | `sim/run.h` | in main first: a worker process of explore runs its seeds there |
| [run](run.md) | `sim/run.h` | the test run under one seed |

## Classes

| Class | Header | Description |
|---|---|---|
| [check_failed](check_failed.md) | `sim/failure.h` | what world::check throws when its check is false |
| [explore_options](explore_options.md) | `sim/options.h` | the seeds, the processes, the wall-clock limit, the shrinking, every seed's options |
| [explore_summary](explore_summary.md) | `sim/options.h` | what explore covered when it found nothing |
| [failure](failure/README.md) | `sim/failure.h` | why a run failed, with the seed, the faults and the trace that replay it; an error of the library's ([family::error](../core/family/error.md)) |
| [machine](machine/README.md) | `sim/world.h` | a host, a disk and an environment of the run |
| [machine_options](machine_options.md) | `sim/options.h` | a machine's address, disk, environment and hostname |
| [options](options.md) | `sim/options.h` | a run's schedule, limits, faults, devices, clock and trace |
| [scenario](scenario/README.md) | `sim/run.h` | a test registered by name, for explore's processes |
| [summary](summary.md) | `sim/options.h` | a run that passed: its steps, time, trace hash and faults |
| [world](world/README.md) | `sim/world.h` | the run a test is in: its machines, network, clock and checks |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [failure_kind](failure_kind.md) | `sim/options.h` | why a run failed: a check, an exception, a deadlock, a limit, an escape... |
| [schedule](schedule.md) | `sim/options.h` | how a run picks the next task: random, PCT, first in |
| [trace_level](trace_level.md) | `sim/options.h` | what of a run's trace is written |

## See also

- [The trace](trace.md): its format, its hash, replaying a seed
- [buggify](../core/buggify.md), [fault](../core/fault.md): the points that inject faults
- [io::simulated_disk](../io/simulated_disk/README.md), [net::simulated_network](../net/simulated_network/README.md): the devices
