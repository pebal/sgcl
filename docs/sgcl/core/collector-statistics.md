[sgcl](../README.md) › [core](README.md) › [collector](collector/README.md)

# sgcl::collector::statistics

```cpp
#include <sgcl/core/collector.h>   // or <sgcl/core.h>

namespace sgcl {
    class collector {
    public:
        struct statistics {
            size_t cycles;
            size_t full_cycles;
            size_t live_objects;
            size_t live_bytes;
            size_t committed_bytes;
            double last_cycle_ms;
            unsigned helper_threads;
            unsigned last_helpers_used;
            bool helpers_enabled;
            double phases_ms[8];
            double cpu_seconds;
            double last_cycle_cpu_ms;
            unsigned helpers_budget;
            unsigned helpers_max;
            size_t root_cells;
            size_t weak_cells;
            size_t registered_threads;
            size_t stack_bytes;
            size_t kept_bytes;
            size_t returned_bytes;
            size_t limit_waits;
            double limit_wait_ms;
            size_t plain_bytes;
            size_t expiry_watching;
            size_t expiry_published;
        };
    };
}
```

`sgcl::collector::statistics` is the counters of the collector's work, what
[get_statistics](collector/get_statistics.md) returns: a plain struct, read without stopping the collector and
without waiting for anything. Beside the cycles, their time and the memory, it holds the counts the collector's costs
grow with: the cells of the roots and of the weak pointers, the threads and the bytes of their stacks, the chunks the
heap keeps and gives back, the allocations that waited at the memory ceiling, the unmanaged memory of the
library's objects that the collector counts, and the nodes of the expiry queues. The values describe the last cycle
that completed, except `committed_bytes`, `live_bytes` and `plain_bytes`, which are read now, and `cpu_seconds`,
`returned_bytes`, `limit_waits`, `limit_wait_ms` and `expiry_published`, which add up since the start. Before the first cycle every counter is zero;
`helpers_max` is the ceiling from the start. New fields are only ever added at the end.

## How it works

[get_statistics](collector/get_statistics.md) reads each field from a counter of its own, without a lock: the
collector's thread stores the counters of a cycle at its end, and an allocation that waited at the memory ceiling adds
itself to `limit_waits` and `limit_wait_ms` when its wait ends, on that path only. The fields are read one after
another, so a cycle that ends during the call may give some of them and the one before it the rest.

Most of the counts are taken from work the cycle does anyway: the threads and the bytes are those the stack scan
reads, the chunks those the trim keeps and gives back. `root_cells` and `weak_cells` are not. Each is a pass of its
own, run in every cycle after the sweep, whether or not the program ever reads the statistics; a pass is skipped only
while the process has no page of its cells, and the library's own `root_ptr`s and `weak_ptr`s count as the program's.
Both run on the collector's thread: the program's threads pay nothing for them. `expiry_watching` and
`expiry_published` are counted by the walk the collector makes over the nodes of the expiry queues anyway, on its own
thread, and cost nothing more; a program without a queue has no walk.

What a pass costs follows the cells of the blocks and pages in use, not the pointers alive at that moment. The pass
over the root cells reads every cell of every block of `root_ptr` cells in use, free cells included (a free cell holds
its own address): 16 cells a block on a 128-byte cache line, 8 on a 64-byte one. The pass over the weak cells reads
the state byte of every slot of the pages of weak cells in use, eight at a load. Neither depends on the size of the
heap or on the number of other objects. With a million `root_ptr`s the first pass takes 0.32 ms a cycle, 0.32 ns a
cell (a full cycle of that program 2.6 ms before, 3.0 ms with it; a young one 0.25 ms before, 0.56 ms with it); with a
million `weak_ptr`s the second takes 0.12 ms (a full cycle 9.8 ms before, 9.9 ms with it; a young one 3.2 ms before,
3.3 ms with it); at a thousand neither shows (measured on an arm64 Mac, 10 November 2026).

A program past its peak, which made many such pointers and destroyed most of them, pays for what its cells still
occupy. A block of root cells is a root while its thread may still hand out a cell of it (a thread takes the cells of
a block in order and does not reuse a freed one); after that, the first cycle that finds every cell of it free gives
it up, and a later sweep frees it, at the latest that of the next full cycle; until then its cells are read. A block
that keeps a single `root_ptr` is read whole. A weak cell is a managed object of its own, freed by the sweep that
finds no `weak_ptr` holding it (a full cycle's, for a cell older than the last cycle); a page of weak cells is read
while one cell on it lives, and no longer once the page, emptied, has gone back to the heap. So a few survivors
scattered over many blocks or pages keep those blocks and pages in the passes.

Like the stacks, the pages of cells are those the cycle's registration took: a thread registered while a cycle runs,
and a block of `root_ptr` cells or a page of weak cells first used then, are counted from the next cycle.

`plain_bytes` is the count the collector starts its cycles by beside the managed pages: the unmanaged memory that the
library's objects took for themselves from the library's counted allocator and have not given back
([How it works: counted unmanaged memory](../../garbage_collector/how-it-works.md#counted-unmanaged-memory)). Each
thread counts in a word of its own and brings it to this count when it passes 64 KB either way, and when the thread
ends, so the field is behind the truth by at most 64 KB a thread; it reads 0 while the threads' words still owe more
than the count holds. It counts the bytes asked for, not the size class the system's allocator rounds a block to, and
nothing a program allocates itself: a program's `new` and `malloc` memory, a standard container's, is not in it.
Reading it costs a relaxed load; keeping it costs no pass of the collector's.

## Member objects

| Field | Description |
|---|---|
| `cycles` | the cycles completed since the start |
| `full_cycles` | of which full: all of them unless the collection is generational ([config](config.md): `generational`) |
| `live_objects` | the objects marked by the last cycle |
| `live_bytes` | the managed memory in use by the allocators now: the pages in use, garbage not yet swept included, so at least what the live objects take |
| `committed_bytes` | the managed memory committed now, as [get_committed_memory](collector/get_committed_memory.md) |
| `last_cycle_ms` | the wall time of the last cycle, in milliseconds |
| `helper_threads` | the helper threads started so far |
| `last_helpers_used` | of which the last cycle used |
| `helpers_enabled` | whether the helpers are on for the next cycle ([config](config.md): `helpers_growth_threshold`) |
| `phases_ms` | the wall time of each phase of the last cycle, in milliseconds, named by `collector::phase_names[i]`: registration, states, roots, marking, updated states, sweep, page release, trim. The eight add up to `last_cycle_ms`, give or take the clock. |
| `cpu_seconds` | the CPU time of the collector's threads (its own, its helpers, and the thread that gives the emptied pages back to the allocators and the heap while the next cycle runs) over the cycles since the start, in seconds: each thread reads its own clock around a cycle, a task or a batch of pages. Over an interval, its growth divided by the interval's wall time is the share of cores the collector took |
| `last_cycle_cpu_ms` | the CPU time of the collector's threads in the last cycle, in milliseconds, with the batches of pages given back since the cycle before; over `last_cycle_ms`, the cores the cycle used on average |
| `helpers_budget` | the helpers a pass of the last cycle could take, the rung of the budget that cycle decided at its start ([config](config.md): `helpers_budget_start`); `0` while the helpers are off |
| `helpers_max` | the most helpers: `config::sweep_threads_max`, or one less than the hardware threads; at least 1, at most 253. While the pages of a cycle are given back on their own thread, a pass takes at most one helper fewer than this, so that with the default the collector's threads are never more than the hardware's |
| `root_cells` | the cells of `root_ptr`s, and of `box_ptr`s lying outside managed memory, in use after the last cycle's sweep: one for every `root_ptr` that exists, whatever it holds, null included, a copy with a cell of its own; a cell its `root_ptr`'s destructor gave back no longer counts. Counted by a pass of its own in every cycle ([How it works](#how-it-works)) |
| `weak_cells` | the cells of `weak_ptr`s after the last cycle's sweep: one for every `weak_ptr` made from a `tracked_ptr` or a `root_ptr`, its copies sharing it; a cell whose object died counts while a `weak_ptr` holds it, and one no `weak_ptr` holds any more until the sweep that frees it. The weak containers hold theirs the same way. The cells alone: the node of an [expiry_queue](expiry_queue/README.md) is not counted here, nor a weak pointer handed out of one, which holds its node's cell (`expiry_watching`). Counted by a pass of its own in every cycle ([How it works](#how-it-works)) |
| `registered_threads` | the program's threads whose stacks the last cycle scanned: every thread that has made a `tracked_ptr` or a managed object and had not begun to end at the scan. The collector's own threads are not among them, nor a thread that never touched the library |
| `stack_bytes` | the bytes of those stacks the scan read: of each, from the stack pointer the thread recorded at an allocation in the cycle, or published while blocked in the library, up to the stack's top; else every page of the stack the thread has touched |
| `kept_bytes` | the chunks of 2 MB whose every page is free and which the heap keeps committed for reuse after the last cycle's trim, in bytes: a free chunk waits `config::heap_trim_idle_cycles` cycles, then goes back to the system unless it is among the `config::heap_free_chunk_reserve` kept ([config](config.md#the-managed-heap)); under memory pressure every free chunk goes at once, and this is 0. `committed_bytes - live_bytes - kept_bytes` is about the free pages of the chunks in use, about only, since two of the three are read now and one at the last cycle |
| `returned_bytes` | the chunks the trims have given back to the system since the start, in bytes; a chunk committed again and given back again counts again |
| `limit_waits` | the allocations the heap refused (at the memory ceiling, or with no room left in its range) that waited for a full collection, since the start: each waiting allocation once, several threads refused at once each. A refusal on a thread that holds a `pause_guard` or runs a sweep's destructors waits for nothing and is not counted, nor a wait the collector's end cut short |
| `limit_wait_ms` | the wall time of those waits, in milliseconds, summed over the threads that waited: two threads waiting together count both, so the sum may exceed the time that passed |
| `plain_bytes` | the unmanaged memory the library's objects hold now from its counted allocator, in bytes asked for, behind by at most 64 KB a thread: with the pages, what the collector starts a cycle by ([How it works](#how-it-works)) |
| `expiry_watching` | the nodes of [expiry_queue](expiry_queue/README.md)s still watching after the last cycle: one for every `watch()` whose object lives and whose queue's container the collector keeps. A container the program let go of is kept until a cycle finds it unreachable: one that an earlier cycle marked, until the next full cycle, since the young cycles between keep every object an earlier cycle marked. Each is read once by every cycle, young or full; a full collection costs about 8 ns more a watching node ([How it works](expiry_queue/README.md#how-it-works)). A node made after the last cycle began is counted from the next |
| `expiry_published` | the nodes the cycles have published to expiry queues since the start: one for every `watch()` of an object a cycle swept while that cycle kept its queue's container, whether the program has taken it out of the queue yet or not; a node published into a container the program had let go of, which young cycles keep until the next full one, is counted too, though no queue hands it out |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<tracked_ptr<int>> kept;
    for (int i : range(10000)) {
        kept.push_back(make_tracked<int>(i));
    }
    // optional, for the demonstration only: the collector runs its cycles by itself
    collector::force_collect(true);
    collector::statistics s = collector::get_statistics();

    double phases = 0;
    for (double ms : s.phases_ms) {
        phases += ms;
    }
    println("{} cycles, {} full, last {:.3f} ms, the phases {:.3f} ms", s.cycles, s.full_cycles,
            s.last_cycle_ms, phases);
    println("{} objects, {} KB live, {} KB committed", s.live_objects, s.live_bytes / 1024,
            s.committed_bytes / 1024);
}
```

Sample output:

```text
3 cycles, 2 full, last 0.258 ms, the phases 0.258 ms
10001 objects, 960 KB live, 4096 KB committed
```

The share of cores the collector took while a program made garbage, and what its last cycle used:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <chrono>

using namespace sgcl;

int main() {
    auto start = sgcl::clock::now();
    collector::statistics s1 = collector::get_statistics();
    for (int round : range(50)) {
        vector<tracked_ptr<int>> garbage;
        for (int i : range(100000)) {
            garbage.push_back(make_tracked<int>(round + i));
        }
    }
    // optional, for the demonstration only: the collector runs its cycles by itself
    collector::force_collect(true);
    collector::statistics s2 = collector::get_statistics();
    double elapsed = std::chrono::duration<double>(sgcl::clock::now() - start).count();

    println("{} cycles in {:.3f} s, the collector took {:.2f} cores", s2.cycles - s1.cycles,
            elapsed, (s2.cpu_seconds - s1.cpu_seconds) / elapsed);
    println("last cycle {:.3f} ms, {:.3f} ms of CPU; helpers: budget {} of {}", s2.last_cycle_ms,
            s2.last_cycle_cpu_ms, s2.helpers_budget, s2.helpers_max);
}
```

Sample output:

```text
14 cycles in 0.412 s, the collector took 0.21 cores
last cycle 0.731 ms, 0.729 ms of CPU; helpers: budget 0 of 23
```

What the collector's work grows with: the cells of roots and of weak pointers, the threads and the bytes of their
stacks, the chunks the heap keeps and gave back, the waits at the ceiling:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <vector>

using namespace sgcl;

int main() {
    tracked_ptr config = make_tracked<int>(42);
    std::vector<root_ptr<int>> handles;  // a std container holds its pointers by roots
    for (int i : range(100)) {
        handles.push_back(config);
    }
    vector<weak_ptr<int>> observers;
    for (int i : range(10)) {
        observers.push_back(weak_ptr<int>(config));
    }
    {
        vector<int> large(32 << 20);  // 128 MB, dropped at the end of the scope
    }
    // optional, for the demonstration only: the collector runs its cycles by itself;
    // three, so that the trim gives back the chunks that stayed free
    for (int i : range(3)) {
        collector::force_collect(true);
    }
    collector::statistics s = collector::get_statistics();

    println("{} root cells, {} weak cells", s.root_cells, s.weak_cells);
    println("{} threads, {} KB of their stacks read", s.registered_threads, s.stack_bytes / 1024);
    println("{} MB kept, {} MB given back", s.kept_bytes >> 20, s.returned_bytes >> 20);
    println("{} waits at the ceiling, {:.3f} ms", s.limit_waits, s.limit_wait_ms);
}
```

Sample output:

```text
100 root cells, 10 weak cells
1 threads, 64 KB of their stacks read
64 MB kept, 66 MB given back
0 waits at the ceiling, 0.000 ms
```

## See also

- [get_statistics](collector/get_statistics.md): what returns it
- [type_statistics](collector-type_statistics.md): the live objects by type
- [sgcl::collector](collector/README.md)
