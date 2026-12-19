[sgcl](../README.md) › [core](README.md)

# Benchmarks: core

The setup, the machine, the environments and how the timers and the memory are read are described with [the benchmarks of the engine](../../garbage_collector/benchmarks.md); the numbers here were taken the same way. The SGCL and `std` columns are from a run on 4 October 2026 at `-O3`, one case a process in a clean environment (`env -i`: the shell of the earlier runs set `MallocNanoZone=0`, which turns macOS's nano allocator off and had made the `std` columns slower), the best of three; the Go and Java columns are from the run of 19 September 2026 (`-O2` on the C++ side then), not run again.

## Containers
`benchmarks/containers.sh` runs each container case in a process of its own against the `std` counterpart: one million elements, nanoseconds per operation, the footprint of the built container and the peak resident size of the run; the table is the best of three runs of the script per case (4 October 2026, `-O3`), and one run differs from the next by a tenth and more in the map rows, the machine's spread at this size, and one session from another by as much as a half (the sorted map's insertion took 296 ns in the morning of that day and 457 in the afternoon, the same binary, both sides alike). The footprint is what the container occupies once the garbage of building it is gone: for SGCL the pages holding live managed objects after a full collection (free slots left in a page by erasures stay counted, they are reusable by objects of that type), for `std` the bytes malloc reports in use (blocks freed and kept by malloc are not counted). The peak RSS adds what waits for a collection on one side and what malloc keeps on the other.

The node containers cost what `std`'s do or less, the sorted map is level with `std::map` and the hash map a quarter behind `std::unordered_map`: allocation is the collector's, iteration is a plain load per step, a node is as big as its `std` counterpart and pays no malloc rounding (a 24-byte list node takes 32 bytes from malloc). A `push_back` compares two words of the vector object, stores the element and stores the count; the count is reloaded on the next push (a store the compiler cannot keep in a register across the growth call), which `std::vector` avoids with its end pointer, and a fresh buffer is fresh pages, faulted in on first touch, where `malloc` hands back memory it already touched. The maps pay for the write barriers on the links they relink. The table has one SGCL column: a `sgcl::` container pays the test of the mode on its root word and nothing per element (a `sgcl::vector<sgcl::tracked_ptr<T>>` stores `sgcl::tracked_ptr`s, since an element type that names a `tracked_type` is stored as that type, one word in the same mode inside a managed buffer or node, and hands them out as `sgcl::tracked_ptr<T>&`), and the `sgcl::` variant of `bench_containers` measures within the run-to-run spread of the `sgcl::` one.

| Case | SGCL ns | `std` ns | SGCL footprint | `std` footprint | SGCL peak | `std` peak |
|---|---|---|---|---|---|---|
| vector push_back | 2.0 | 1.4 | 8.8 MB | 8.0 MB | 22 MB | 22 MB |
| vector of pointers, copy and walk | 2.6 | 8.1 (`shared_ptr`) | 16.4 MB | 31.3 MB | 32 MB | 68 MB |
| deque push both ends | 2.0 | 1.3 | 8.9 MB | 7.7 MB | 15 MB | 14 MB |
| list push_back / iterate | 17.1 / 1.9 | 20.9 / 1.7 | 23.0 MB | 30.5 MB | 31 MB | 37 MB |
| list erase every other | 19.6 | 21.5 | 23.0 MB | 15.3 MB | 31 MB | 37 MB |
| forward_list push_front | 13.6 | 16.9 | 15.3 MB | 15.3 MB | 23 MB | 21 MB |
| map insert / find / iterate | 287 / 212 / 95 | 275 / 224 / 90 | 45.9 MB | 45.8 MB | 62 MB | 60 MB |
| set insert | 253 | 274 | 38.2 MB | 45.8 MB | 54 MB | 60 MB |
| map insert / find | 126 / 172 | 99 / 138 | 39.3 MB | 43.1 MB | 87 MB | 69 MB |
| map erase half | 328 | 256 | 39.3 MB | 27.8 MB | 76 MB | 69 MB |
| map of pointers | 72 | 94 (`shared_ptr`) | 47.0 MB | 88.9 MB | 93 MB | 115 MB |

## Strings

What it costs, in nanoseconds per operation, against a `std::string` member, Go's string and Java's `String` (`benchmarks/core/string.cpp` and its Go and Java counterparts, the setup of [Containers](#containers), one thread): 2 M strings of 10 and of 100 characters made from a text buffer and stored in nodes, copied from node to node, hashed once each as a map key would be, and hashed eight times in a row (a key used again and again); `sgcl::string` in the same managed nodes. Making and copying store into two million old nodes right after a full collection, and the first store into an old object after a collection takes the barrier's slow path, so the C++ program runs those loops four times, the nodes emptied between the passes outside the timing, and the table gives the steady state, the mean of the last three (the first pass of `sgcl::string`'s copy is 4.2 ns, printed apart as `first_pass`); Go and Java run each loop once after their collection:

| Operation, length | `sgcl::string` | `std::string` | Go string | Java `String` |
|---|---|---|---|---|
| make, 10 | 9.2 | 2.5 | 10.1 | 23.3 |
| make, 100 | 15.4 | 12.5 | 22.3 | 32.4 |
| copy, 10 | 1.9 | 1.7 | 1.3 | 1.1 |
| copy, 100 | 1.9 | 13.8 | 1.4 | 6.6 |
| hash once, 10 | 3.1 | 1.9 | 5.4 | 5.0 |
| hash once, 100 | 8.2 | 11.1 | 8.7 | 14.6 |
| hash 8 times, 10 | 0.9 | 1.7 | 5.5 | 0.9 |
| hash 8 times, 100 | 1.4 | 9.4 | 7.3 | 1.9 |

Below its small buffer (22 characters in libc++, 15 in libstdc++ and MSVC) a `std::string` costs no allocation, and no type that allocates can match that: a `string` of a few characters costs a managed allocation to make ([Allocation](../../garbage_collector/how-it-works.md#allocation)), as a Go string does. Past the buffer, a `std::string` costs an allocation to make, an allocation and a copy per copy (14 ns for 100 characters), and a `free` in the sweep for each; a `string` costs the same allocation once, a word and the barrier per copy (1.9 ns, whatever the length, a little over a small `std::string`'s 24 bytes, 1.7), and nothing in the sweep. A copy in Go is two words without a barrier while the collector is idle; in Java a reference through ZGC's store barrier. The first hash reads the characters everywhere (the `string`'s is its keyed hash of the characters, plus the store that keeps it: a nanosecond over `std::string`'s at ten characters, three under it at a hundred); the `string` and Java's `String` keep it in the object and pay a load from then on (the eight-times row: one computation and seven loads), where `std::string` and Go read the characters every time. What the table does not show is the sweep: two million nodes with 100-character strings freed in 31 ms with `string`s and 46 ms with `std::string`s, whose buffers `free` returns one by one, and the other way round for ten characters (24 ms against 17: two million more objects, where the `std::string`s lay inside their nodes). So `std::string` remains the member for text of a few characters made and dropped, and `string` is the member for text that is kept, shared and compared: names, keys, symbols, the leaves of a document.

A piece of a string, [substr](string/substr.md) and the trims, is a slice of the string's object since October 2026,
where it was a string of its own (DESIGN 642). Measured as the change was made (an A/B of the library before and
after in one process, the cases round-robin, `-O3`, `env -i`, a load average of 14 to 24, nanoseconds per piece at 10
and at 100 characters): a piece taken and read costs 4.6 and 5.5 ns from `substr`, against 10.3 and 14.0 for the
string it was, 17.9 and 19.1 from `trim`, against 23.7 and 27.4, and 4.8 and 6.6 from `trim_prefix`, against 10.7 and
14.5; a trim with nothing to cut is unchanged (10.2 against 10.3), and so are the lookups of a map by a slice, a
string and a view. A piece made a string of its own, `string(s.substr(pos, n))`, costs 14.2 and 19.1 ns against
11.1 and 15.9: the slice is made first, a copy of the owner's word with its barrier, and the characters copied
after. Against Go, 2 M pieces kept in nodes (`bench_string substr` and `trim`, and `benchmarks/go/string`, a load
average of 20 to 23, two runs each): `substr` 5.6 to 7.9 ns at 10 characters and 7.2 to 8.2 at 100, against Go's
`s[1:n-1]` at 2.0 to 2.1 and 1.6 to 2.0, three to four times behind; `trim` 14.9 to 18.0 and 18.7 to 18.9, against
`strings.TrimSpace` at 6.6 to 6.7 and 8.1 to 11.4, about twice; the peak resident size 197 to 238 MB against 161 to
177 at 10 characters and 560 to 755 against 542 to 775 at 100. A piece kept in a node is two copies of the owner's
word, the slice the call returns and its store into the node, each through the write barrier, and the slice's
destructor clears its two pointers; Go stores two words without a barrier while its collector is idle. The trim
reads Unicode white space where `strings.TrimSpace` has a path of its own for ASCII.

## Text

The hash of a string is keyed (four words drawn once per process) and faster than the standard library's unkeyed
hash at every length: 2.4 ns for three bytes, 4.2 ns for a hundred, 10 GB/s over a long text; a string computes it
once and keeps it ([string](string/README.md)).

The questions about a text stand on `utf8::ascii_run`, which reads a run of ASCII eight bytes at a time
([utf8](utf8/README.md)). `utf8::count`, what `rune_count()` is, reads 0.04 ns a byte over ASCII, where it read 0.60 a code
point at a time and Go's `utf8.RuneCountInString` reads 0.34; `to_lower()` and `to_upper()` of a string read 0.11 ns
a byte over ASCII, where they read 4.4 decoding a code point at a time.

## Weak pointers

Nanoseconds per operation against `std::weak_ptr`, Go's `weak.Pointer` and Java's `WeakReference`, one thread and four threads on objects of their own (`benchmarks/core/weak_ptr.cpp` and its Go and Java counterparts, the setup of [Containers](#containers)):

| Operation, threads | `sgcl::weak_ptr` | `std::weak_ptr` | Go `weak.Pointer` | Java `WeakReference` |
|---|---|---|---|---|
| lock, 1 | 1.9 | 12.2 | 6.1 | 1.0 |
| lock, 4 | 1.9 | 12.7 | 6.2 | 1.1 |
| lock of an expired pointer, 1 | 0.9 | 1.5 | 5.2 | 1.0 |
| lock of an expired pointer, 4 | 1.0 | 1.5 | 4.0 | 1.1 |
| copy, 1 | 1.5 | 8.2 | 6.3 | 0.8 |
| copy, 4 | 1.5 | 8.8 | 6.4 | 0.9 |
| make from a strong pointer, 1 | 5.0 | 8.7 | 18.4 | 3.6 |
| make from a strong pointer, 4 | 5.7 | 8.8 | 18.7 | 7.2 |

A lock is the cell read twice around a hazard store, then a `tracked_ptr` built; on an expired pointer the first read finds the expiry bit and the lock returns at once; a copy is a `tracked_ptr` copy; making one is an 8-byte allocation and the write barrier's test of the object's state ([weak_ptr: How it works](weak_ptr/README.md#how-it-works)). `std::weak_ptr` pays two atomic count updates per lock and per copy, and contended ones when threads share an object. Go's `weak.Pointer` is a handle the runtime hands out and resolves in a call (`Value`), and making one allocates the handle; Java's `WeakReference` is an object whose referent is read through ZGC's load barrier, the cheapest lock of the four, and making one is an allocation the collector has to discover.

## The review of September 2026

The containers were reviewed whole on 19 September 2026 and the findings fixed in one pass; the ones that changed a cost were measured apart, with probes of the same shape as the matrix (`-O2`, a million or two hundred thousand elements, the headers before and after in the same probe), since none of them is a row of the table:

| What | Before | After |
|---|---|---|
| `sorted_map<long, long>` copied, 1,000,000 keys, per element | 96 to 99 ns | 58 to 62 ns |
| `sorted_map<std::string, int>` copied, 200,000 keys, per element | 58 to 60 ns | 24 to 27 ns |
| `map<std::string, int>` built from a range of 200,000 `std::pair<std::string, int>`, per element | 135 to 169 ns | 73 to 95 ns |
| `weak_map<Node, int>` insertion of a new object | 81 to 101 ns | 76 to 94 ns |
| `ordered_map` `to_back` of the element already last (an LRU touching its newest) | 19.6 to 20.3 ns | 10.6 ns |
| `deque<long>` of 1,000,000, `operator[]` in a loop, per element | 0.51 ns | 0.30 ns |
| `vector<int>` of 20,000, 2000 × `resize(size() + 1)` | 2000 reallocations | 1 |

The copy of a map inserted element by element, with a comparison and the rebalancing per node; it copies the tree shape for shape now, a node per element with its colour and its links, no comparison and no rebalancing ([sorted_map](sorted_map/sorted_map.md)). A range of `std::pair<Key, T>` into a hash map converted each pair to the element type twice before the node copied it a third time; the key is hashed and looked up where it is now and copied once ([map](map/insert.md)). The weak containers searched twice per insertion, once to look and once inside the table's own insert, and built the value on the stack before moving it in; one search, the value built in place on a miss ([weak_map](weak_map/emplace.md)). `to_back` relinked an element already at the back, eight stores with the write barrier on the LRU's most frequent hit; a load and nothing more now ([ordered_map](ordered_map/to_back.md)). The deque read its own map and blocks with the atomic load of a `tracked_ptr`, which the compiler cannot hoist out of a loop; the plain load a container uses on its own buffer now, except in `emplace_back`'s fast path, where the plain load made the compiler emit a slower loop (measured, kept as it was). `resize(n)` reserved exactly `n`, so a resize by one at a time reallocated every time; it grows as a push grows now ([vector](vector/README.md#modifiers)). What the review fixed without a cost to show is on the pages: the erase paths of the lists write nothing to a node after its element is destroyed and hold every node through its own destructor, a node handle dying in a sweep leaves its node to the sweep, `deque::erase` on an empty deque, `vector::insert` within the capacity under an exception, the constexpr of `array<T, N>`, the range constructors of the tree from a range of another type, `merge` across the hash tables' two node layouts, the bound of `weak_multimap::erase(iterator)`, the move assignment of `expiry_queue`.

## The deque's destruction, October 2026

On 20 October 2026 the deque stopped leaving its elements to its blocks when it dies in a sweep: it destroys them itself wherever it dies, as a `vector` does, and its blocks have nothing to destroy ([deque](deque/README.md)). The change was measured with `bench_containers` against the code before it and against `std::deque` in the same binary (`-O3`, one case a process under `env -i`, the two builds side by side and run in turn, two runs a side, under a load average of 13 to 21, so a difference under about 5 % is undecided); none of it is a row of the table, whose deque row is from 4 October. Pushing 100 million elements at both ends in turn takes 1.55 ns a push, where it took 2.08 to 2.11, against 1.70 to 1.77 for `std::deque`: a push writes nothing into the block but the element now. Popping 60 million elements at both ends in turn is unchanged, 1.73 ns against 1.74 to 1.76, and `std::deque` takes 2.58. A window of 1024 elements travelling through the deque, what a `queue` or a `stack` does, takes 1.88 ns a step, from 2.02 to 2.03, against 2.97 to 3.00. A walk over 20 million elements, twenty times, measured 0.63 to 0.68 ns an element against 0.59 to 0.66 before, with the code of the iteration and the layout of the blocks unchanged: undecided under that load; `std::deque` reads 0.56 to 0.62.

The destruction costs what it did or less. A deque of 4 elements with a destructor, made and destroyed 6 million times, takes 98 to 136 ns a deque, where it took 140 to 161, and stays 2.4 to 2.6 times `std::deque`'s 40 to 52: a map and a block are allocated for each deque. Destroying one deque of 80 million such elements takes 3.07 to 3.53 ns an element, level with 3.06 to 3.46 before, against 2.30 to 2.83. 150 million elements in deques of 1000, each held by a managed object dropped as it is made, so that the sweep destroys them, take 2.33 to 2.51 ns an element, against 2.36 to 2.58 before, with the process's CPU time 0.56 s where it was 0.59; `std::deque`, deleted at once on the program's thread, takes 1.47 to 1.69, the difference being the collector's CPU. The peak resident size equals the old code's in every case (832 MB for the pushes, 503 MB for the pops, 8 MB for the window).

A block keeps the size it had, 4104 bytes for 8-byte elements, 15 to a 64 KB page. Blocks of exactly 4096 bytes, 16 to a page, would take 6 % less memory, but with them pops at both ends in turn took 2.44 to 2.59 ns in seven runs of eight, against 1.58 to 1.68 with the blocks as they are, so they were left out.
