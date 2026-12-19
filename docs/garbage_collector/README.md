# The garbage collector

The pages about the engine: how the collector works, how it stands next to the alternatives and in the benchmarks, and what it gives a program to see what it is doing. The interface of the collector itself (a forced cycle, statistics, the memory limit) is a class of the `core` module, [collector](../sgcl/core/collector/README.md); the constants that size and tune it are on [config](../sgcl/core/config.md), a header of the same module; the code of the engine is in `sgcl/core/detail/`.

| Topic | What it is |
|---|---|
| [the engine in short](overview.md) | the collector in a page: the mechanism, the pointer maps, the stack roots, the generations, the memory |
| [next to the alternatives](alternatives.md) | the collector against `shared_ptr`/`unique_ptr`, Go and Java with ZGC, in one table |
| [benchmarks](benchmarks.md) | the setup and the numbers: allocation, a pointer copy, binary-trees, a shared graph, a large live tree, and what the tables say and do not; the benchmarks of the containers and of the lock-free containers are with their modules |
| [how it works](how-it-works.md) | the engine: the heap, a slot's states, the barrier, the roots, a cycle phase by phase, epochs and parity, young and full cycles, marking in parallel, the weak phase, the cells of the `root_ptr`s and when to use which pointer, allocation, what makes it pause-free |
| [diagnostics](diagnostics.md) | the tools and the cases: what is alive and why, what a rule broken looks like, what a cycle costs, a race with the collector; the debugger |

## In short

The collector is a concurrent, non-moving, generational mark-and-sweep with a Dijkstra insertion barrier. The program never stops for it: there is no stop-the-world phase, no safepoint a thread has to reach, no handshake in the hot path, no allocation that waits for a cycle and no write barrier that does more than store a byte. A mutator thread runs at the same speed whether the collector is idle or in the middle of a cycle; the collector and its helpers take cores of their own and the memory that accumulates between two cycles. In numbers, on an Apple M2 Ultra: a pointer copy is 1.4 ns onto the stack and 1.8 ns into an object (`shared_ptr`: 4.7 ns alone, 100–300 ns on a shared object), an allocation 2.8 ns (malloc: 17 ns), and the tails of a mutator's latency are the scheduler's, not the collector's.

- **No reference counts**: a `tracked_ptr` is one word, copied with a store and a byte of state; the objects it points to may form any graph, cycles included.
- **One word, one place**: a `tracked_ptr` lives in managed objects and on stacks, where the collector looks; `root_ptr` is the root for everywhere else, a global or a `std` container, over a cell of a managed block.
- **Deterministic where it matters**: `unique_ptr` destroys its object at scope exit, on the thread that owns it; a `tracked_ptr` hands the destructor to the collector.
- **Precise heap, conservative stacks**: the heap is traced through a map per type of the words that may hold a pointer, which the collector builds by elimination as it goes, so constructors register nothing; the stacks are scanned while the threads keep running.
- **Weak pointers** one word wide, expired by the cycle that finds the object unreachable and still compared and hashed by their object, so they key maps and sets; `expiry_queue` hands out an expired weak pointer of each object it watches, on your thread, once the object is gone.
- **Dynamic type**: `type()`, `is<U>()` and `as<U>()` on any pointer, including `tracked_ptr<void>`, without virtual functions.
- **Diagnostics**: cycle counters and phase times, live objects and bytes by type, what holds an object and what it retains, LLDB formatters; read without stopping the collector.
- **Memory under control**: a committed-memory ceiling (90% of the cgroup or physical limit by default), a collection forced before it and the program ended with a diagnostic past it, instead of the OOM killer.
