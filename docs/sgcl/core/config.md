[sgcl](../README.md) › [core](README.md)

# sgcl::config

```cpp
#include <sgcl/core/config.h>   // or <sgcl/core.h>

#define SGCL_LOG_PRINT_LEVEL 0

namespace sgcl::config {
    static constexpr auto long_sleep_time = std::chrono::seconds(30);
    static constexpr auto short_sleep_time = std::chrono::seconds(3);
    static constexpr auto pressure_sleep_time = std::chrono::milliseconds(100);
    static constexpr size_t page_size = 0x10000;
    static constexpr size_t chunk_size = 0x200000;
    static constexpr size_t cache_line_size = 128;
    static constexpr size_t l1_line_size = 128;   // on Apple silicon; 64 elsewhere
    static constexpr size_t heap_reserve_factor = 4;
    static constexpr size_t heap_reserve_minimum = size_t(64) << 30;
    static constexpr size_t heap_reserve_floor = size_t(1) << 30;
    extern const size_t heap_free_chunk_reserve;          // SGCL_HEAP_FREE_CHUNK_RESERVE
    extern const unsigned heap_trim_idle_cycles;          // SGCL_HEAP_TRIM_IDLE_CYCLES
    static constexpr size_t heap_limit_percent = 90;
    static constexpr size_t heap_pressure_percent = 75;
    static constexpr size_t stack_clear_size = 0x10000;
    static constexpr size_t stack_guard_margin = 0x8000;
    static constexpr size_t max_types_number = 4096;
    static constexpr size_t sweep_page_threshold = 256;
    extern const size_t release_thread_pages;             // SGCL_RELEASE_THREAD_PAGES
    extern const size_t sweep_threads_max;                // SGCL_SWEEP_THREADS_MAX
    extern const size_t mark_object_threshold;            // SGCL_MARK_OBJECT_THRESHOLD
    extern const unsigned mark_prefetch_window;           // SGCL_MARK_PREFETCH_WINDOW
    extern const unsigned backoff_max;                    // SGCL_BACKOFF_MAX
    extern const unsigned workers;                        // SGCL_WORKERS
    extern const unsigned worker_spin_microseconds;       // SGCL_WORKER_SPIN_US
    extern const unsigned blocking_threads;               // SGCL_BLOCKING_THREADS
    extern const unsigned blocking_idle_milliseconds;     // SGCL_BLOCKING_IDLE_MS
    static constexpr size_t io_buffer_size = 0x2000;
    static constexpr size_t io_copy_buffer_size = 0x8000;
    extern const size_t helpers_growth_threshold;         // SGCL_HELPERS_GROWTH_THRESHOLD
    extern const unsigned helpers_budget_start;           // SGCL_HELPERS_BUDGET_START
    static constexpr size_t stack_scan_threshold = size_t(4) << 20;
    static constexpr size_t stack_scan_segment = size_t(256) << 10;
    static constexpr bool generational = SGCL_GENERATIONAL;
    static constexpr unsigned young_cycles_max = 8;
    static constexpr size_t full_cycle_growth_percent = 100;
}
```

`sgcl/core/config.h` holds the constants that size and tune the collector: the page and chunk sizes of the managed
heap, the memory ceiling, the stack clearing, when the helper threads join in, the generations; and the defaults of
the scheduler, the blocking pool and the buffers of io. All of them are in `namespace sgcl::config`, readable from a
program (`sgcl::config::page_size`). Three kinds:

- The constants of the layout and of the fixed policy (`page_size`, `chunk_size`, the lines, `stack_clear_size`,
  `io_buffer_size`, ...) are `static constexpr`: constant expressions, changed by editing the header and building
  the library again.
- The tunables (`workers`, `backoff_max`, `sweep_threads_max`, ...) are settings of the library's build: their
  defaults are fixed when the library is built, from macros given to that build, and their values are defined
  in the library, once. The header declares them `extern const`: a program reads the library's value at run
  time, in its own code and in the inline code of the headers it compiles. They are not constant expressions.
- The settings that change the layout of what the library and its programs share, or the protocol of their
  inline code (the sanitizer, `SGCL_GENERATIONAL`, `SGCL_STACK_SP`, `SGCL_LOG_PRINT_LEVEL`, async's
  `SGCL_REACTOR_IN_WORKERS`, and `SGCL_SIMULATION`, the variant of [sim](../sim/README.md)), are macros that the
  library and every program are compiled with alike; the link-time tag checks that they are.

## Rules

- The library is compiled once and linked by the program ([Building and linking](#building-and-linking)). A
  tunable is the library's: given to the library's build, it is the value every program that links the library
  reads, and a program needs no variant of the library for it. A `-D` of a tunable that only the program gets
  reaches nothing: no header names the macros of the tunables, so the program reads the library's values, as the
  library's own code does, and the two never run with different ones.
- The sanitizer, the generations (`SGCL_GENERATIONAL`), the recorded stack pointers (`SGCL_STACK_SP`), the log's
  level (`SGCL_LOG_PRINT_LEVEL`), the scheduler's workers reading the reactor's queue (`SGCL_REACTOR_IN_WORKERS`,
  `1` by default where the reactor is a kqueue: macOS, FreeBSD) and the variant of the library
  (`SGCL_SIMULATION`: `1` in `sgcl_sim`, the library of [sim](../sim/README.md)) are checked at link time: a
  program built otherwise than the library fails to link, naming an undefined `sgcl_abi_v7_...` symbol
  (`sgcl_abi_v7_plain_g1_sp1_l2_r1_sim0`: no sanitizer, generations on, stack pointers recorded, level 2, the
  workers at the reactor's queue, the library without the simulation). A program that needs another value of
  one of these links a library built with it. The `v7` is the version of what the headers' inline code takes the
  library's shared words to mean and of the layout of the tables it makes for the library to read: a program
  compiled with older headers (`v1` before a weak pointer's word could carry the collector's mark, `v3` and `v4`
  before a value's table of operations grew, `v5` before its walks gave the node of the element they hand out,
  `v6` before it told a range whose iterator gives its elements by value) fails to link the same way.
  The timers' thread on a condition variable (`SGCL_TIMERS_CONDVAR`, on Apple's systems; a kqueue there
  by default) is a setting of the library's build alone, as a tunable is: the timers' state is the library's.
- The sizes of the heap (`page_size`, `chunk_size`, the lines) are part of its layout, and the defaults fit every
  platform the library runs on: they are read-only in practice. The header asserts that `page_size` is a power of
  two of at most 64 KB and that a chunk is 32 pages.

## How it works

A tunable is a constant of the library, defined once in it, initialized before any code runs (constant
initialization, no initializer that runs at start), and declared `extern const` in the header. The library's own
code reads the value its build was given as a constant; a program and the inline code of the headers read the
library's definition: one load from memory, where a constant of the header was an immediate operand before. The
inline code reads a tunable where its work starts (a pool's thread cap when the pool first grows, the idle time
when a pool is made), never per element: the backoff of a contended word, the one inline loop that reads one,
reads the cap after its pause instructions, which take some 9 to 40 ns each, so the load adds nothing a
contended exchange would see. A tunable that a program wants as a constant expression (an array's size, a
`static_assert`) is not one: the program reads it at run time.

### Setting a macro

In CMake, the list `SGCL_DEFINITIONS` when the library is configured: the library is built with it. CMake keeps
the tunables (`SGCL_LIBRARY_SETTINGS` in `CMakeLists.txt`) to the library's build and gives the others, the tag's
and the code paths', to every program that links `sgcl` as well.

```sh
cmake -S sgcl -B build -DSGCL_DEFINITIONS="SGCL_GENERATIONAL=0;SGCL_SWEEP_THREADS_MAX=4"
```

```cmake
set(SGCL_DEFINITIONS "SGCL_GENERATIONAL=0;SGCL_MARK_OBJECT_THRESHOLD=262144")   # before add_subdirectory(sgcl)
add_subdirectory(sgcl)
target_link_libraries(app PRIVATE sgcl)
```

A variable a project sets so before `add_subdirectory(sgcl)` holds for every option of the library, over a value
in the build directory's cache (a `-D` of the command line). A project that leaves the choice to the command line sets
nothing. The two paths of the benchmarks' references, `SGCL_IMMER_INCLUDE` and `SGCL_CODEC_LIBS_ROOT`, are no options of
the library: they are given with `-D`.

Without CMake, a tunable is a `-D` on the command line of the library's sources (`src/`), and a setting of the
tag a `-D` on the command line of every source of the library and of the program. A `#define` before the first
include of a header reaches the program's translation unit alone: for a tunable it reaches nothing, for a setting
of the tag it fails the link; a program that needs settings of the tag of its own links a library built with them
(the tests of the collector's log, at `SGCL_LOG_PRINT_LEVEL=3`, link such a variant, `sgcl_library_variant` in
`CMakeLists.txt`). The library's settings and their defaults:

| Macro | Kind | Default |
|---|---|---|
| `SGCL_HEAP_FREE_CHUNK_RESERVE`, `SGCL_HEAP_TRIM_IDLE_CYCLES`, `SGCL_RELEASE_THREAD_PAGES`, `SGCL_SWEEP_THREADS_MAX`, `SGCL_MARK_OBJECT_THRESHOLD`, `SGCL_MARK_PREFETCH_WINDOW`, `SGCL_HELPERS_GROWTH_THRESHOLD`, `SGCL_HELPERS_BUDGET_START` | tunables of the collector ([Member objects](#member-objects)) | the table's |
| `SGCL_BACKOFF_MAX`, `SGCL_WORKERS`, `SGCL_WORKER_SPIN_US`, `SGCL_BLOCKING_THREADS`, `SGCL_BLOCKING_IDLE_MS` | tunables of concurrent and async ([Concurrency](#concurrency)) | the table's |
| `SGCL_WORKER_STACK_CLEAR` | tunable: the dead stack a worker of the [scheduler](../async/scheduler/README.md) zeroes before it looks for work and before it sleeps, in bytes | `4096` in an optimized library (`__OPTIMIZE__`; MSVC: `NDEBUG`), `65536` at `-O0` |
| `SGCL_GENERATIONAL`, `SGCL_STACK_SP`, `SGCL_LOG_PRINT_LEVEL` | in the tag | `1`, `1`, `0` |
| `SGCL_REACTOR_IN_WORKERS` | in the tag | `1` on macOS and FreeBSD, `0` elsewhere |
| `SGCL_TIMERS_CONDVAR` | the library's build (on Apple's systems; elsewhere the timers are on a condition variable anyway) | not defined |
| `SGCL_DIAGNOSTICS` | the library's build: the diagnostic build of the engine, the collector's check of the words its pointer maps dropped as data and its report ([diagnostics](../../garbage_collector/diagnostics.md#an-object-dies-too-early)) | `0`, in every build type |

The diagnostic build is the library configured with `-DSGCL_DEFINITIONS=SGCL_DIAGNOSTICS=1` (beside other settings
in the same list, `"SGCL_DIAGNOSTICS=1;SGCL_GENERATIONAL=0"`), with or without `NDEBUG`: a Debug build without it
does not make the check, an optimized build with it does. A program needs no setting and no build of its own: CMake
keeps the macro to the library's build, no header reads it, and every program linking the library built so gets the
report. The check costs a pass, per object traced, over the words its type's map dropped, and a record of those
words per type.

### SGCL_LOG_PRINT_LEVEL

What the library prints to `std::cout`, prefixed `[sgcl]`, from `0` to `3`. `0` (the default) prints nothing. `1`
prints the start, stop and termination of the collector thread, and every `force_collect()` and
`get_live_objects()` call with the id of the calling thread. `2` adds one line per cycle: the pages allocated and
freed since the previous cycle, the live pages, the objects created and removed, the live objects, the kind of the
cycle (full or young), whether the helpers are on and how many the cycle used, the cycle's time and the total so
far. `3` adds the registration and exit of every mutator thread and the collector's pauses for
`get_live_objects()`. A diagnostic, not a log for production. [slog::collector_log](../slog/README.md#the-collectors-log)
makes the same lines records of a logger instead ([collector: its log](collector/README.md#its-log)).
A library built with `-DSGCL_DEFINITIONS=SGCL_LOG_PRINT_LEVEL=2` prints one line per cycle on stdout. The level
is checked at link time, as the sanitizer and the generations are: a program compiled at another level than its
library (a `#define` of its own, a `-D` the library's build did not get) fails to link, naming the undefined
`sgcl_abi_v7_..._l<level>_...` of its build, rather than running with its inline code at one level and the library's at
another.

### Building and linking

The library is compiled: the headers hold the templates and the short and hot functions, and the rest is compiled
once, in `src/`, into the library `sgcl`, which a program links. The collector, the heap and the registry of the
threads are defined in the library alone: one of each per process. With CMake:

```cmake
add_subdirectory(sgcl)
target_link_libraries(app PRIVATE sgcl)
```

`sgcl` is a static library by default; the option `SGCL_SHARED` builds a shared one (`.dylib`, `.so`) instead.
Linking `sgcl` adds its include path, its settings (`SGCL_DEFINITIONS`), the threads library, the archive of the
optional headers' units, `sgcl_tables` (installed beside the library as `lib/libsgcl_tables.a` and exported as
`SGCL::sgcl_tables`, which `SGCL::sgcl` links), and, on Apple's systems, the frameworks the library calls
(Security, CoreFoundation, ImageIO, CoreGraphics, Accelerate, CoreServices, Foundation). The library is built as
the program is: the same compiler, the same sanitizer; a Release program may link a Debug library and the other
way round. Under clang and GCC the library's own targets compile with `-Werror=return-type`, so a function that falls
off its end without a value stops their build; the option stays in the library's directory and does not reach the
program's targets.

A project that adds the library so gets the library alone. `SGCL_BUILD_TESTS` is on by default only where the tree is
configured by itself, `SGCL_BUILD_BENCHMARKS` nowhere; in another project nothing of either is built, and neither
googletest nor a library the tests compare with is looked for. In the library's own tree
`cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DSGCL_BUILD_BENCHMARKS=ON` configures the benchmarks too, and
what they alone compare with is looked for only then. The library puts no flag, definition or language standard
on the project's own directory: what a program needs comes with `target_link_libraries`, in a project configured with
`SGCL_SANITIZER` (`address`, `address,undefined`, `thread`) the sanitizer's flags too. To its programs the library's
headers are system headers, whichever of the two ways it comes: the compiler gives the warnings of the program's own
sources alone. A project with sanitizer flags of its own gives them in `CMAKE_CXX_FLAGS` or before
`add_subdirectory(sgcl)`, so that the library is compiled with them, and beside the address sanitizer under clang
`-fsanitize-address-use-after-return=never`: the collector scans the real stack for roots.

`cmake --install build --prefix <dir>` installs the library, its headers and its licences, from a project that adds
it too. A program of the installed library, configured with `-DCMAKE_PREFIX_PATH=<dir>`, finds it there; the library
has no version number yet, so a version given to `find_package` finds nothing:

```cmake
find_package(SGCL REQUIRED)
target_link_libraries(app PRIVATE SGCL::sgcl)
```

A program links `SGCL::sgcl` alone. The CMake function `sgcl_embed_files` ([embedded_fs](../io/embedded_fs.md)) and the
simulation's variant, `sgcl::sim`, are not installed: they come with `add_subdirectory(sgcl)`.

The option `SGCL_LIBRARY_PCH` compiles the library's sources with a precompiled header of `<sgcl/core.h>` and the std
headers most of them include. It is on when sgcl is built as a project of its own and off when a program adds it with
`add_subdirectory`, where `set(SGCL_LIBRARY_PCH ON)` before `add_subdirectory(sgcl)` turns it on. It changes the time of
the library's compile and nothing a program can observe: over the library's 789 units, compiled 24 at a time by
Homebrew's clang 23.1.2 in Release, 26 % less CPU, for a header of about 40 MB per library target. Under CMake's
Makefile generator a source added to or removed from the library then compiles every source of the library again, since
the generator writes each source's options for the header into one file of the target that every object depends on;
under Ninja it compiles that source alone. A change of a header the precompiled header holds (`<sgcl/core.h>` and the
headers it includes) compiles every source again under either generator.

The optional headers — the dictionaries, the multi byte encodings and the CJK collations of txt
([dictionaries](../txt/dictionaries.md), [encodings](../txt/encodings.md), [collation](../txt/collation.md)) and
the tz database ([tzdata](../time/tzdata.md)) — keep their tables in that archive, an object a header: a program
takes an object, and runs its header's registration, only when one of its files includes the header, the library
static or shared. A program that includes none of them takes nothing of the archive. The 17 objects are 5.96 MB of
code and data, and the shared library is about 6 MB smaller without them (Release, macOS arm64). On Windows a shared library still holds them as its own and registers them all at its load.

### One engine per process

A process has one heap and one collector when every image in it that uses sgcl (the program, a plugin, any
`.so`/`.dylib`/`.dll` built with sgcl inside) links the same library. The static library linked into two images of
one process gives each image a copy of the engine: two heaps and two collectors, each blind to the other's pointers
and threads. Such a process links `sgcl` as a shared library, every image of it (`-DSGCL_SHARED=ON`).

The library tells the two copies apart at run time: each copy claims the process when its image is loaded (a static
initializer of the library), through a marker in the environment of the process, `SGCL_ENGINE` (on Windows, the
process's environment block, under a mutex named after the process), which names the claiming copy by an address
and a random number kept there. A copy that finds the marker naming another copy, alive in this process, ends the
program with a line naming both images, the one loaded second first:

```text
[sgcl] two copies of sgcl's engine in one process: /path/plugin.so and /path/app (first) each hold one, with a heap and a collector of its own; when more than one image of a process (the program and a dynamic library) uses sgcl, every one of them must link sgcl as one shared library (CMake: -DSGCL_SHARED=ON)
```

A copy is a second engine whether it allocates or not: a library built for Debug keeps its symbols of default
visibility, and the dynamic linker merges the inline part of the two copies (the thread-locals of the allocation
path) but not the rest, so the plugin's allocations run on the program's engine while its calls into the library
run on its own copy. It costs one environment lookup and one `setenv` per image of the library, at its load, and a
pipe made and closed when a marker is already there; nothing after. A marker the process inherited (an `exec`
keeps the environment, and on POSIX the process id) names memory that no longer holds the number: it is replaced.
The child of a `fork` keeps the parent's engine and its marker, and children spawned by the program see the
variable as any other. What the marker cannot see: a copy loaded while the program has removed the variable from
its environment, and a copy whose own claim the dynamic linker sends to the other copy's code (a Debug library on
Linux, in a program that exports its symbols with `-rdynamic`). The variable is written with `setenv`, which the C
library does not order against a `getenv` on another thread: a library loaded while other threads read the
environment is a race of the C library's.

### Release builds and symbols

Every inline function and template a program instantiates from the headers is, by default, a weak exported symbol
of the program: its mangled name goes into the string table, and the dynamic linker binds it at start. In a
program of any size this is more than the code. The async example (a generator, a task, `println`) built with `-O3`
was 1.43 MB, of which 621 KB code and 645 KB the linker's tables: 347 KB of symbol names, 133 KB of bindings, 62 KB
of the export list. Hidden visibility and no local symbol table brought the same program to 788 KB, with the code
unchanged.

The CMake option `SGCL_HIDDEN_VISIBILITY`, on by default, does that for the library and every program that links
it, in a Release build only: `-fvisibility=hidden -fvisibility-inlines-hidden` in the compilation and `-Wl,-x` in
the link. It also drops from the link the functions of the library that the program never calls (`-dead_strip` on
Apple's linker, `-ffunction-sections` and `--gc-sections` elsewhere): an object of the library holds every body of
its header, and a program that calls one would otherwise carry them all (a small program: 175 KB of code
without, 117 KB with). It has no effect with MSVC.

A shared library is built with hidden visibility in every build and exports what the headers declare `SGCL_API`:
the public API and what the inline code of the headers calls. The state of the inline functions and templates
that stay in the headers is exported too, one copy per process. A program that links it keeps the option on.
What the library throws is caught by the program's `catch` by type: `bad_expected_access` and every error type of
the modules (`io::error`, `encoding::error`, `txt::stencil_error`, the `errc` enumerations, ...) have default type
visibility, which gives their typeinfo and vtable, not their functions, to every image (a type hidden in the library
would have a typeinfo of its own there, another type to the program). It costs nothing on a path that does not
throw (a managed copy of an error reads its type record through the GOT).

Turn the option off for a shared library of the program's own (not `sgcl`) that links the static `sgcl` and has an
API of its own: with hidden visibility, its own symbols are not exported either. Such a library is the only image of
its process that uses sgcl; when the program uses sgcl as well, both link the shared library
([One engine per process](#one-engine-per-process)).

```cmake
set(SGCL_HIDDEN_VISIBILITY OFF)   # before add_subdirectory(sgcl)
add_subdirectory(sgcl)
target_link_libraries(app PRIVATE sgcl)
```

Without CMake, the library is every `.cpp` of `src/` compiled with the tree's root on the include path, but those of
`src/sim/` (the simulation variant's) and the units of the optional headers (`src/txt/dictionaries/`,
`src/txt/encodings/`, `src/txt/collation/`, `src/time/tzdata.cpp`, `src/time/detail/tzdata_tables.cpp`), which are an
archive of their own, `libsgcl_tables.a`. The program is compiled with the same root on its path and the same flags in
a Release build, and links the library, here the one CMake built of the tree `sgcl` in `build/`; a program that includes an optional header (`sgcl/txt/dictionaries/`, `sgcl/txt/encodings/`,
`sgcl/txt/collation/`, `sgcl/time/tzdata.h`) links `build/libsgcl_tables.a` too, before `build/libsgcl.a`, since
its objects call the library and GNU ld reads each archive once, in order:

```sh
clang++ -std=c++20 -O3 -DNDEBUG -fvisibility=hidden -fvisibility-inlines-hidden -I sgcl app.cpp \
    build/libsgcl_tables.a build/libsgcl.a -framework ImageIO -framework CoreGraphics -framework CoreFoundation \
    -framework Accelerate -framework Security -framework CoreServices -framework Foundation \
    -Wl,-x -Wl,-dead_strip -o app
```

The frameworks and `-dead_strip` are for Apple's systems; elsewhere `-pthread` and `-Wl,--gc-sections` stand in their
place.

## Member objects

The constants, each with the macro that sets it where there is one. A macro is a setting of the library's build
([Setting a macro](#setting-a-macro)), and the constant it sets is the library's value, read at run time; the
other constants are changed by editing the header.

#### The collector's sleep

| Constant | Value | Description |
|---|---|---|
| `long_sleep_time` | `std::chrono::seconds(30)` | How long the collector thread sleeps after a cycle when nothing wakes it. It is woken earlier by allocation, when a thread takes a fresh page, or brings its count of the library's counted unmanaged memory to the collector, and what was allocated since the last cycle exceeds a quarter of what was in use after it plus 16 pages, 1 MB ([the rule](../../garbage_collector/how-it-works.md#young-and-full-cycles)), and by `force_collect()`. A program that allocates steadily never sees the long sleep. The cycle that runs when the sleep ends is chosen like any cycle not forced ([The generations](#the-generations)): a young one, unless `young_cycles_max` young ones have run since the last full cycle, the live memory grew by `full_cycle_growth_percent` since it or the heap is under memory pressure; with `generational` off, a full one. An idle program therefore sees a young cycle every 30 seconds and a full one every ninth cycle, about every 4.5 minutes. |
| `short_sleep_time` | `std::chrono::seconds(3)` | The sleep after a cycle whose sweep freed more than a quarter of what the previous cycle took from the heap, plus 16 pages (1 MB): in pages, or in the library's counted unmanaged memory given back. More garbage is likely coming. |
| `pressure_sleep_time` | `std::chrono::milliseconds(100)` | The sleep while the committed memory is above `heap_pressure_percent` of the ceiling. |

#### The managed heap

| Constant | Value | Description |
|---|---|---|
| `page_size` | `0x10000`, 64 KB | The page of the managed heap. Small objects live in pools of pages; buffers larger than a page take contiguous page ranges. `collector::get_committed_memory() / config::page_size` is the number of pages committed. |
| `chunk_size` | `0x200000`, 2 MB | The heap is one virtual range reserved at first use and backed lazily; pages come from chunks of this size, aligned to it, which are the unit of commit and decommit and huge-page friendly. A chunk is 32 pages: one 32-bit free mask. |
| `cache_line_size` | `128` | The line on which structures written by different threads are kept apart: 128 bytes covers Apple silicon, x86 uses 64. |
| `l1_line_size` | `128` on Apple silicon, `64` elsewhere | The line of the platform's L1 cache: the size of a block of cells a container's pointers share, 16 cells on a 128-byte line, 8 on a 64-byte one. |
| `heap_reserve_factor` | `4` | The virtual range reserved for the managed heap is this many times the physical memory, at least `heap_reserve_minimum`. The reservation costs no physical memory; it shows up as the process's virtual size only ([Memory](../../garbage_collector/overview.md#memory)). |
| `heap_reserve_minimum` | `size_t(64) << 30`, 64 GB | The smallest range reserved. |
| `heap_reserve_floor` | `size_t(1) << 30`, 1 GB | When the system refuses the reservation, half of it is tried, and so on down to this, below which the library prints a message and terminates the process. |
| `heap_free_chunk_reserve` (`SGCL_HEAP_FREE_CHUNK_RESERVE`) | `32`, 64 MB | Entirely free chunks are returned to the system once they have been free for `heap_trim_idle_cycles` whole cycles (two on Apple's systems, one elsewhere), except this many, kept committed for reuse, since taking a returned chunk back costs a page fault per 4 KB at the first touch on Linux and about 1 µs a 16 KB page on macOS, paid by the `MADV_FREE_REUSE` call in the allocation that takes the chunk. Under memory pressure nothing is kept. `collector::get_committed_memory()` counts the kept chunks; a program that wants the committed size to follow its live size more closely lowers the reserve, at that cost when it grows again: `-DSGCL_HEAP_FREE_CHUNK_RESERVE=8` keeps 16 MB, not 64. |
| `heap_trim_idle_cycles` (`SGCL_HEAP_TRIM_IDLE_CYCLES`) | `2` on Apple's systems, `1` elsewhere | The whole cycles a chunk with no page in use stays committed before the trim at the end of a cycle returns it to the system, beyond the `heap_free_chunk_reserve` chunks that stay. Two on Apple's systems: a program that drops a buffer of 64 MB or more each round keeps three such rooms in turn (the live one, the one dropped and not swept yet, a free one); after one cycle the trim would return the free room at every cycle, and the next round would take it back and pay its pages' cost again, about 1 µs a 16 KB page on macOS, 4 ms for 64 MB; after two, both free rooms stay. Nothing more is kept at idle: two cycles after the last free, the free chunks are down to the reserve. One elsewhere, until the cost is measured on Linux and Windows. Under memory pressure every free chunk goes back at the first trim that finds it, whatever the setting. Zero returns every free chunk beyond the reserve at the first trim after it is freed. What it does not cover: a program that takes its freed room again only after more cycles than this still pays that cost, on macOS in the `MADV_FREE_REUSE` call of the allocation that takes the chunk back, on Linux at the first touch of each page; the setting keeps a rotation of rooms from paying it every round, it does not make taking memory back cheaper. |
| `heap_limit_percent` | `90` | The default ceiling on committed managed memory, a share of the effective memory limit (the cgroup limit on Linux, else the physical memory), leaving the rest to everything outside the managed heap. `SGCL_MEMORY_LIMIT` in the environment (bytes with K, M or G, or a percentage, read once when the heap is first used) and `collector::set_memory_limit()` override it at run time, the call over the environment; `0` disables it. At the ceiling an allocation forces a full collection and, failing that, ends the program with a line on stderr ([collector](collector/README.md#the-memory-limit)). |
| `heap_pressure_percent` | `75` | Above this share of the ceiling (`collector::get_memory_limit() / 100 * config::heap_pressure_percent` bytes) the collector cycles every `pressure_sleep_time` and returns every free chunk at once. |
| `max_types_number` | `4096` | How many distinct managed types a program may create objects of: every `T` of `make_tracked<T>`, the cells of `weak_ptr` among them; the buffers of the containers and the frames of managed coroutines are allocated by size class, not by element type, and take a handful of slots in all. Each type gets an allocator slot per thread. The 4097th type prints a message to `stderr` and terminates the process; a program that generates types raises the constant in the header. |

#### The stacks

| Constant | Value | Description |
|---|---|---|
| `stack_clear_size` | `0x10000`, 64 KB | Stack roots are found by scanning the used part of every thread's stack, so words left behind by dead frames can keep an object alive until they are overwritten. `collector::force_collect()`, `get_live_object_count()`, `get_live_objects()` and `get_type_statistics()` first zero this many bytes of stack below the caller's frame; `collector::clear_stack(bytes)` zeroes any amount ([Stack roots](../../garbage_collector/overview.md#stack-roots)). |
| `stack_guard_margin` | `0x8000`, 32 KB | The zeroing never comes closer than this to the end of the thread's stack, and never touches pages the stack has not touched yet. |
| `stack_scan_threshold` | `size_t(4) << 20`, 4 MB | The stacks are scanned by the collector thread while the pages they have used add up to less than this; above it the helpers read the stacks too. Only the pages a stack has actually touched are read. |
| `stack_scan_segment` | `size_t(256) << 10`, 256 KB | The piece of a stack a helper reads at a time, collecting the words that point into the heap for the collector thread to mark: reading only, no shared state. |

#### The helper threads

| Constant | Value | Description |
|---|---|---|
| `sweep_page_threshold` | `256`, 16 MB of pages | The sweep (destructors, freeing of slots) runs on the collector thread while it keeps up. Once a cycle has at least this many pages of garbage to sweep, helper threads share the work: one per quarter of the threshold, up to `sweep_threads_max` and the budget (`helpers_budget_start`), parked between cycles, so they cost nothing while idle. |
| `release_thread_pages` (`SGCL_RELEASE_THREAD_PAGES`) | `1024`, 64 MB of pages | The pages a cycle emptied go back to the allocators' buffers and to the heap on a thread of their own, while the next cycle runs, once a cycle releases at least this many (a large object's range counting as one); fewer the collector gives back itself, at once, since waking that thread costs more than the work (a few hundred pages take about 0.02 ms). A cycle reported to a caller waiting for one has its pages back either way. `-DSGCL_RELEASE_THREAD_PAGES=1`: every release on that thread. |
| `sweep_threads_max` (`SGCL_SWEEP_THREADS_MAX`) | `0` | The most helper threads, for the sweep, the marking and the reading of the stacks; `0` is one less than the hardware threads, at least 1 (253 at most, given or not: the marking numbers its threads in a byte). While the pages of a cycle are given back on their own thread (`release_thread_pages`), that thread counts against the ceiling: a pass takes at most one helper fewer than the ceiling. Only a ceiling: a cycle takes as many as the budget gives (`helpers_budget_start`). `collector::get_statistics()` reports how many were started and how many the last cycle used. `-DSGCL_SWEEP_THREADS_MAX=2`: at most two helpers, for a program that needs its cores. |
| `mark_object_threshold` (`SGCL_MARK_OBJECT_THRESHOLD`) | `64 * 1024` | While the helpers are on (the collector behind the allocation, `helpers_growth_threshold`), marking shares them once the previous cycle marked at least this many objects: one helper per quarter of it, up to `sweep_threads_max` and the budget (`helpers_budget_start`). Every thread traces from a stack of its own and hands half of it to an idle one; the mark bit is set atomically. Below the threshold, and whenever the helpers are off, the collector thread marks alone, which is cheaper for a small live set or a collector that keeps up. A cycle of a few hundred thousand objects that falls behind its allocators marks on the pool: the cycle is shorter, fewer of them run back to back, and less garbage waits for a sweep, for some more CPU. `-DSGCL_MARK_OBJECT_THRESHOLD=1048576`: parallel marking only from a million live objects. |
| `mark_prefetch_window` (`SGCL_MARK_PREFETCH_WINDOW`) | `8` | The parallel marking traces the objects it pops from its stack through a window of this many, each prefetched as it enters and traced as it leaves, so that the cache misses of a depth-first walk over a graph laid out by allocation overlap instead of waiting one at a time: a random graph marks in half the time (5.3 ns per object instead of 9.5 for 65536 roots); a tree laid out in the order it is traced gains nothing, the hardware prefetcher being ahead already. A power of two; `0` traces straight from the stack. |
| `helpers_growth_threshold` (`SGCL_HELPERS_GROWTH_THRESHOLD`) | `size_t(16) << 20`, 16 MB | Whether the helpers are used at all is decided by growth, not by allocation: a collector that keeps up leaves the live memory flat however much is allocated. When the live memory grows by this many bytes between two cycle starts, measured from the lowest live memory seen since the helpers were last switched off (so that a few MB per cycle add up like one spike), the helpers switch on; they switch on as well whenever a cycle ends with the rule that starts the next one met already (the collector runs cycle after cycle without a sleep: it is behind the allocation). How many a pass takes is then the budget's (`helpers_budget_start`); they park when it falls below one. Reading the stacks is not subject to this policy: it does not come from allocation. `0` keeps the helpers always on with the budget at `sweep_threads_max`, for measurements and tests. `statistics::helpers_enabled` says whether they are on for the next cycle. |
| `helpers_budget_start` (`SGCL_HELPERS_BUDGET_START`) | `2` | The helpers a pass may take when they switch on (taken as 1 for `0`, and as the ceiling above it): the first rung of a ladder that doubles it up to `sweep_threads_max`, 2, 4, 8, 16, 23 on 24 hardware threads. A cycle that ends behind the allocation with the memory in use grown past twice the level the rung was taken at (the memory in use then, at least `helpers_growth_threshold`) and 4 MB (the collector loses ground: the helpers double as the heap does) is a rung up; a cycle behind without that growth holds the rung; every two cycles in a row that keep up are a rung down, the same rungs in reverse (23, 16, 8, 4, 2), and below the first the helpers switch off, but each step down also waits for a full cycle that kept up since the step before, and none comes while the last full cycle ended behind: the young cycles of a large live set that stays flat keep up cheaply while its full cycles fall behind, and stepping down on them alone left the full cycles to mark almost without helpers while the garbage piled up (at most one rung a full cycle). A pass takes the fewer of the budget and the helpers its work is worth (one per quarter of `sweep_page_threshold` or `mark_object_threshold`), so that a short burst costs a few helpers and a collector that keeps losing ground gets all of them. |

#### The generations

| Constant | Value | Description |
|---|---|---|
| `generational` (`SGCL_GENERATIONAL`) | `1`, `true` | Generational collection with sticky mark bits: a young cycle keeps the marks of the previous cycles, traces only the objects marked for the first time and the marked objects on pages a pointer was stored into since the previous cycle (the card the write barrier sets), and sweeps only the unmarked. Garbage among the marked objects waits for a full cycle ([Generations](../../garbage_collector/overview.md#generations)). On by default: the young cycles cut the collector's CPU by a quarter to two thirds and the memory by a third on a large live heap, at 0.3 ns per store of a pointer into a heap object (the card: a shift and a byte read). `-DSGCL_GENERATIONAL=0` switches them off: every cycle is full and the barrier does no carding, for a program that links objects more than it allocates them and holds little; `statistics::full_cycles` then equals `statistics::cycles`. |
| `young_cycles_max` | `8` | A full cycle runs after this many young ones; also when the live memory grew by `full_cycle_growth_percent` since the last full cycle, under memory pressure, and for every `force_collect()` and counting function, which therefore report complete collections. |
| `full_cycle_growth_percent` | `100` | The growth of the live memory since the last full cycle that makes the next one full. |

#### Concurrency

| Constant | Value | Description |
|---|---|---|
| `backoff_max` (`SGCL_BACKOFF_MAX`) | `4096` on arm64, `1024` on x86, `65536` elsewhere | The longest wait of the exponential backoff of a failed compare-exchange on a contended word ([concurrent::stack](../concurrent/stack/README.md)), in pause instructions: a thread that loses the exchange pauses once before its next attempt, twice as long after each next loss, up to this many. The cap is a time, some 40 µs, and the default count is that time over the cost of the platform's pause: `isb` on arm64 takes 9 ns on an Apple M2 (4096), `pause` on x86 about 40 ns on Skylake and later and a few on older cores (1024), and where there is no pause instruction a turn of the loop takes a nanosecond or less (65536). Sixteen threads at one word take the Treiber stack from 740 ns per operation to 23 with 4096 on arm64 and to 40 with 1024; what one operation may wait under that contention is the cap. `0` retries at once. |
| `workers` (`SGCL_WORKERS`) | `0` | The number of worker threads of the [scheduler](../async/scheduler/README.md) when neither the program (`async::scheduler::set_workers`) nor the environment (`SGCL_WORKERS=4 ./app`, read once at the scheduler's first start) says otherwise; `0` is the hardware concurrency; 64 at most. The workers are started by the first `spawn`. |
| `worker_spin_microseconds` (`SGCL_WORKER_SPIN_US`) | `20` | How long a worker with nothing to run looks for work (the global queue, the other workers' queues) before it sleeps in the kernel, in microseconds: a task made ready in that window costs no wake through the kernel; a longer window costs a core per idle worker for that long. The same window is spun by a thread of the blocking pool that has run its jobs (one at a time) before it parks, and by a thread's `wait()` for a job of the pool before it blocks; `0` turns every spin off. The default when neither `async::scheduler::set_worker_spin` nor `SGCL_WORKER_SPIN_US` in the environment sets it. |
| `blocking_threads` (`SGCL_BLOCKING_THREADS`) | `0` | The most threads the [blocking pool](../async/spawn_blocking.md) grows to, for the calls a task hands off with `spawn_blocking`, when neither `async::blocking_pool::set_threads` nor `SGCL_BLOCKING_THREADS` in the environment sets it; `0` is the larger of 64 and four times the hardware concurrency: the threads block rather than compute, so there are more of them than cores. A job that finds every thread busy and the pool at its cap waits in the queue for the next thread to free up. |
| `blocking_idle_milliseconds` (`SGCL_BLOCKING_IDLE_MS`) | `10000` | How long an idle thread of the blocking pool waits for a job before it exits, in milliseconds: a program that stopped blocking has no threads for it after that long; `async::blocking_pool::set_idle_time` changes it at run time. |

#### The buffers of io

| Constant | Value | Description |
|---|---|---|
| `io_buffer_size` | `0x2000`, 8 KB | The block a [buffered reader or writer](../io/buffered_reader/README.md) holds in front of its stream. A buffered reader's is one managed array without a header, since the lines it hands out are slices of it, so a divisor of `page_size` fills whole pages: 8 KB gives eight to a page. A buffered writer's is unmanaged memory of its own until its first async operation, and managed from its first async write on. |
| `io_copy_buffer_size` | `0x8000`, 32 KB | The block `io::copy` moves the data through, on the stack of the call. `async_copy`'s block is managed, since the operation may run on the blocking pool and outlive the frame of a task let go of: the slice it is given holds the block. |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Prints the configuration the library was built with, next to what the
// collector does with it. Build the library with SGCL_GENERATIONAL=0 or
// SGCL_SWEEP_THREADS_MAX=2 in SGCL_DEFINITIONS to see the values change.
int main() {
    println("page {} KB, chunk {} MB, {} free chunks kept committed", config::page_size / 1024,
            config::chunk_size / 1048576, config::heap_free_chunk_reserve);
    println("generational: {}, a full cycle after {} young ones or {}% growth",
            (config::generational ? "yes" : "no"), config::young_cycles_max,
            config::full_cycle_growth_percent);
    size_t threads = thread::hardware_concurrency();
    size_t helpers = config::sweep_threads_max ? config::sweep_threads_max
                                               : (threads > 1 ? threads - 1 : 1);
    println("helpers: at most {}, {} at first, sweeping from {} pages, marking from {} objects, "
            "switched on by {} MB of growth", helpers, config::helpers_budget_start,
            config::sweep_page_threshold, config::mark_object_threshold,
            (config::helpers_growth_threshold >> 20));
    println("stack: {} KB zeroed before a count, {} KB guard", config::stack_clear_size / 1024,
            config::stack_guard_margin / 1024);

    // the ceiling the defaults produced on this machine, and the pressure line under it
    size_t ceiling = collector::get_memory_limit();
    println("ceiling {} MB ({}% of the limit), pressure above {} MB", (ceiling >> 20),
            config::heap_limit_percent, (ceiling / 100 * config::heap_pressure_percent >> 20));

    // some work, then the counters that the constants above shape
    vector<tracked_ptr<int>> kept;
    for (int i : range(100000)) {
        kept.push_back(make_tracked<int>(i));
    }
    // optional, for the demonstration only: the collector runs its cycles by itself
    collector::force_collect(true);
    auto s = collector::get_statistics();
    println("{} cycles, {} full; helpers {}, {} started; {} pages committed", s.cycles,
            s.full_cycles, (s.helpers_enabled ? "on" : "off"), s.helper_threads,
            collector::get_committed_memory() / config::page_size);
}
```

Sample output:

```text
page 64 KB, chunk 2 MB, 32 free chunks kept committed
generational: yes, a full cycle after 8 young ones or 100% growth
helpers: at most 23, 2 at first, sweeping from 256 pages, marking from 1048576 objects, switched on by 16 MB of growth
stack: 64 KB zeroed before a count, 32 KB guard
ceiling 58982 MB (90% of the limit), pressure above 44236 MB
4 cycles, 2 full; helpers off, 0 started; 64 pages committed
```

## See also

- [collector](collector/README.md): the functions that read and override what the constants set (`get_statistics`,
  `get_memory_limit`, `set_memory_limit`, `clear_stack`)
- [Generations](../../garbage_collector/overview.md#generations), [Memory](../../garbage_collector/overview.md#memory),
  [Stack roots](../../garbage_collector/overview.md#stack-roots): how the collector uses them
- [Threads](../async/README.md#threads), [Dependencies and usage](../../../README.md#dependencies-and-usage)
- `tests/core/generational.cpp`, `tests/core/heap.cpp`, `tests/core/sweep.cpp`, `tests/core/marking.cpp`: the
  constants exercised
