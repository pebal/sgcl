[sgcl](../README.md) › core

# sgcl::core

```cpp
#include <sgcl/core.h>   // namespace sgcl
```

The collector and the pointers, the value types and the containers: what every other module is built on, and
everything that stands in `sgcl::` itself. The module depends on nothing but the standard library. Every other
module is a directory and a namespace of its own ([the modules](../README.md)).

The word by which every type of the library holds its memory is `tracked_ptr<T>`: the pointer the collector
follows, one word. The collector finds such words in two places only, inside managed objects and on the stacks of
threads, so a `tracked_ptr`, and every type that holds one (a container, a `string`, an atomic, a weak pointer),
lives there and nowhere else. An object is made on the managed heap by `make_tracked`, which returns a
`unique_ptr`; the collector takes the object over once it is moved into a `tracked_ptr`. What has to live
elsewhere (a global, a `std` container, a lambda on the heap) holds a value with tracked pointers inside, a handle of
the library such as a `string` or an `io::file` among them, in a `box`, which keeps the value in place where the
collector reads the memory and in a managed object of its own elsewhere; a shared object it holds by a `box_ptr`, a
`tracked_ptr` where the collector reads it and a root elsewhere, or by a `root_ptr`, a root wherever it lies, which
is also how a managed object that nothing points to keeps itself alive while its work lasts.

Around the pointer the module gives the value types that keep a tracked pointer apart from data (`variant`, `any`,
`function`, `expected`), the immutable `string` and the `slice` that holds what it views, the containers of the
standard library with their memory on the managed heap, the weak pointer and the containers keyed by objects they
do not keep alive, `atomic` over a pointer or a handle, `duration` and `clock`, the coroutine frames on the
managed heap, and the families every container of the library declares and the mixins that give their shared code. The engine under
it (the heap, the barrier, the roots, a cycle phase by phase) has a chapter of its own,
[the garbage collector](../../garbage_collector/README.md); the code is in `sgcl/core/detail/`.

## The rules

Everything the collector relies on, in one place.

1. An `sgcl::tracked_ptr`, and every `sgcl` type that holds one (a container, an atomic, a weak pointer, a coroutine handle, a `string`), lives inside a managed object or on a stack: never in `new`/`malloc` memory, a standard container, a global, a `thread_local`, a lambda copied to the heap (`std::function`, `std::thread`, `std::async`, `std::packaged_task`; `sgcl::function` and `sgcl::thread` keep the closure in a managed node), a `std::shared_ptr`'s object, an exception object (the runtime allocates it: an exception carries its message as a `std::string`, `runtime_error(msg.c_str())`, and a value with a tracked pointer in a [box](box/README.md) member; `bad_expected_access` shares its error through a [box_ptr](box_ptr/README.md)), or the frame of a coroutine, unless the coroutine's promise derives from `managed_frame` ([Coroutines](../async/README.md#coroutines)). A stack is the stack of a thread, which the collector registers the first time it copies a pointer; an alternate signal stack, a fiber or a `ucontext` is memory the scan never sees, and the library's coroutines are the one form of many stacks it has. Of a stack the collector reads the live frames, down to the stack pointer the thread recorded at an allocation in the cycle or published when it blocked in the library (a `wait()`, a worker's sleep, a system call of `io` that waits on another party or on the medium: a terminal's read, a lock, a child's end, a flush), and every page the stack has touched where the thread said neither: a word a dead frame left lower down keeps its object until the thread runs over it again or blocks. A build of the program with assertions reports a tracked pointer in the wrong place where the word is constructed; an optimized build checks nothing: the word keeps nothing alive, and once nothing else reaches the object it is collected while the word still points at it. A `root_ptr` lives anywhere: it holds its object through a managed cell ([root_ptr](root_ptr/README.md)). But a root is never part of a cycle the collector breaks: placed inside a managed object, a coroutine's frame or anything else its object reaches back to, it keeps itself and all on the way alive for as long as it holds its object. Roots for objects held from outside belong in globals, unmanaged containers and the stacks of plain functions, and a managed object or a frame holds what it needs by a `tracked_ptr`; inside a managed object a `root_ptr` has one use, an object that nothing points to keeping itself alive while its work lasts, by a field set to itself and cleared when the work ends ([root_ptr](root_ptr/README.md#rules)): a clearing forgotten, or a root its object reaches back to by accident, is a leak. The holders that decide by their own address are roots only in unmanaged memory: a [box](box/README.md) keeps a value in place on a stack, in a managed object or a frame, and in a managed object of its own elsewhere; a [box_ptr](box_ptr/README.md) is a traced word on a stack, in a managed object or a frame, and a root's cell elsewhere; a [frame_ptr](frame_ptr/README.md) (a task, a generator) holds its frame through a `box_ptr`, so a task whose frame reaches back to its holder is collected with it. The trap stays where such a holder lies in unmanaged memory that a managed object owns: a `std::vector<box<T>>` (or of `box_ptr`, or of tasks) as a member of a managed object `M` is a vector of roots inside `M`, and a value that reaches `M` keeps `M` alive for good; inside a managed object they belong in a container of the library (`sgcl::vector<box<T>>`), where they lie in place and are traced. Managed memory is an object or an element built as itself, never the raw bytes of a managed buffer used as storage.
2. A `tracked_ptr` does not share storage with data: no `union` with a value, no `std::variant`, no small-buffer `std::function` or `std::any` holding one; `sgcl::variant`, `any`, `function` and `expected` are the ones that keep it apart. A union of two `tracked_ptr`s and `std::optional<tracked_ptr<T>>` are fine.
3. A raw pointer, a reference or an iterator keeps nothing alive by itself; it is valid while a `tracked_ptr` or a container keeps its target, as with `std`.
4. A `tracked_ptr` addresses a managed object or a part of it (a member, a base), never an element of a container's buffer. A `weak_ptr` follows the rules of a `tracked_ptr` (it is one, to a cell) and addresses an object no `unique_ptr` owns.
5. A destructor reads its object's `tracked_ptr` members only through `if_alive()`; its `unique_ptr` members it may use freely. A member container (a `list`, a `sorted_map`, a `vector`, a `deque`) it may clear or leave to its own destructor, both of which destroy the elements there and then, on the collector's thread; it never erases, pops, extracts, splices or merges in it: those store into the tracked words of nodes or a buffer that may die in the same sweep, the use of a member's tracked words this rule forbids. The same holds for the locals of a coroutine the collector destroys (an abandoned task, a generator dropped with what it reaches: [frame_ptr](frame_ptr/README.md)), whose destructors run in the sweep that frees the frame. The library's handles need no such test, in any destructor the collector runs, a managed object's or a frame local's: an operation of a channel, a watch, a broadcast, an event, a semaphore, a promise, a condition variable, a stop source, a wait group or a mutex's guard on a state that dies in the same sweep touches nothing of it and wakes no one, and answers as on a closed state: a send gives `false` and a receive nothing, a close, a set, a release, a notify or a stop does nothing, an acquire gives `false`, a promise's `result()` or `wait()` throws `std::future_error` (`broken_promise`), a blocking wait returns at once, a select serves the case at once as a closed state's (a semaphore's never), and the queries (`closed`, `size`, `empty`, `capacity`, `load`, `version`, `subscribers`, `count`, `available`, `max`) answer empty, closed or zero. Each class's page says what each of its operations answers. Such a handle is used in place in the destructor, never copied or stored: a copy of the word of a state that dies in the same sweep is a store to that state. A build with assertions checks this rule, and each of its messages names it and `if_alive()`. In a destructor the collector runs, a copy, a move, a converting construction, an assignment, a `reset(p)` or a `shade()` of a `tracked_ptr` or a `box_ptr`, a `weak_ptr` made or assigned from a strong pointer (a `tracked_ptr` or a `root_ptr`) and an `expiry_queue`'s `watch()` whose target dies in the same sweep asserts: its barrier would raise the state of an object the sweep is freeing. So does a store with the barrier (an assignment, `reset(p)`, an assignment from a `unique_ptr`) into a word that lies in a managed object dying in the same sweep (a member of the object itself, a node or the buffer of a member container that an erase, a pop or a splice writes), and `*` or `->` on a target that dies in the same sweep, which may be destroyed already. On every thread, the same constructions, assignments, `reset(p)` and `shade()`, the same making of a `weak_ptr` and `watch()`, and the stores without the barrier, assert on a dangling target, one whose object was destroyed (by its `unique_ptr`, or its constructor threw) or whose slot is free (it was collected): a peer a destructor kept without `if_alive()` and copied after the sweep, the object of a deleted `unique_ptr`. Not checked: `get()`, `operator bool` and the comparisons, the reads that touch no state, by which a destructor reaches a child that dies in the same sweep and that nothing else destroys (the containers' destructors read their nodes so; `if_alive()` is built on them), so such a child is read through `get()`, not `->`; and `store(p, barrier::off)` and the constructor with `barrier::off`, which raise no state, test only the dangling target (the library's nested destruction moves the words of dying nodes and buffers that way, inside the sweep). A build without assertions makes none of these checks and evaluates nothing of them: its code is the same, byte for byte, as without them.
6. Objects shared between threads are shared the way any C++ objects are: a `tracked_ptr` written by one thread and read by another needs `atomic` or `atomic_ref`, or the program's own synchronization. The word itself is atomic, so a race on it is never a torn pointer; but a plain copy that races with a store may copy an object the store left unreferenced, which the collector may free before the copy's barrier runs (a build with assertions stops at "a copy of a dangling pointer"): a word another thread writes is read through `atomic` or `atomic_ref`, whose load holds the object by the thread's hazard pointer.

A global, a `std` container or any other unmanaged memory holds a value with tracked pointers inside, a handle among
them, by a [box](box/README.md), a shared managed object by a [box_ptr](box_ptr/README.md) or a
[root_ptr](root_ptr/README.md), and a holder that has to be a `std::shared_ptr` by [to_shared()](tracked_ptr/README.md).

### Containers

The containers of the standard library with their nodes and buffers on the managed heap and the observers built on them (`weak_map`, `weak_set`, `expiry_queue`): a container lives where a `tracked_ptr` may live, its elements are destroyed exactly when `std` destroys them, and the collector reclaims the memory. Each has a header of its own in `sgcl/core/` (`sgcl/core/vector.h`, `sgcl/core/sorted_map.h`...), and `sgcl/core.h` brings them all in; the containers against `std`, in numbers, are on [benchmarks](benchmarks.md). The immutable containers are a module of their own, [immutable](../immutable/README.md).

`vector`, `array`, `dynamic_array`, `inplace_vector`, `deque`, `list`, `forward_list`, `map`, `set`, `multimap`, `multiset`, `sorted_map`, `sorted_set`, `sorted_multimap`, `sorted_multiset`, `ordered_map`, `ordered_set`, `flat_map`, `flat_set`, `flat_multimap`, `flat_multiset` and the adapters `stack`, `queue`, `priority_queue` follow the interfaces of their `std` counterparts, including iterator categories (`std::ranges` algorithms work on them), transparent lookup, node handles, `std::erase`/`std::erase_if`, and three-way comparison — `<=>` in the element's category (`int` strong, `double` partial, a type with `<` alone weak), `char` elements compared as `unsigned char` on every platform, unlike `std::vector<char>`, where `char` is the platform's ([mixin::comparable](mixin/comparable/README.md), [less](less/README.md)). The names go by the order of iteration, not by the history of the standard: `map` and `set` are the hash containers (`std::unordered_map`, `std::unordered_set`), the default in every language of the last twenty years; `sorted_map` and `sorted_set` are the trees (`std::map`, `std::set`), iterated in the order of the keys, with `lower_bound` and `upper_bound`; `ordered_map` and `ordered_set` are hash containers iterated in the order of insertion (Java's `LinkedHashMap`). Code that comes from `std::map` and needs the keys in order goes to `sorted_map`. The flat containers (`flat_map`, `flat_set` and their multi forms, C++23's) keep their elements in sorted vectors: a lookup is a binary search over contiguous memory, faster than a tree's for a map read much more often than it is changed, an insertion moves the elements after it. The containers differ from the standard ones in where their memory lives and when elements die:

- A container holds its buffer or its root node by a `tracked_ptr`, so it lives where one may: on a stack or inside a managed object, never in `new`/`malloc` memory or in a standard container ([The rules](#the-rules), 1). An `array<T, N>` and an `inplace_vector<T, N>` hold their elements inside themselves, and live where their elements may. Iterators are plain pointers, valid exactly when their `std` counterparts are, and may live anywhere: the container roots every element it holds, and a raw pointer in a stack frame is a root of its own under the conservative scan.
- Nodes and buffers are managed objects: an `erase` unlinks a node and the collector reclaims it later; nothing is ever freed by hand, so a cycle through a container is collected like any other cycle.
- The collector reads the elements only where they may hold pointers. A buffer whose element type cannot hold a `tracked_ptr` (trivially default constructible, or smaller than a pointer: `int`, `double`, a plain struct) gets an empty pointer map when it is created, so the marking never reads its contents: a `vector<int>` of a million elements costs a cycle what one object does, and its buffer is not even zeroed on allocation. A node holds links and an element; the words of an element that turn out to be data leave the node type's map at the first node found holding some ([Pointer maps](../../garbage_collector/overview.md#pointer-maps)), and from then on the marking reads the links alone.
- The node containers (`list`, `forward_list`, the maps and sets) destroy an element the moment it is erased, cleared, assigned over or the container is destroyed, and a node handle the element it holds when the handle dies, exactly like `std`, wherever that happens: a container dying in a sweep, inside a managed object nobody refers to any more, destroys its elements in its destructor, on the collector's thread, as a `vector` and a `deque` do. An iterator to an erased element is invalid as in `std`; it keeps the node's memory mapped but not the element. A node itself has no destructor: the collector frees it later and runs nothing on it, and an erased node's memory stays until the next cycle, one cycle longer when the node is erased while a cycle runs.
- `vector`, `array`, `dynamic_array`, `inplace_vector` and `deque` destroy their elements themselves, exactly when `std` does: on removal (`erase`, `pop_back`, `pop_front`, `clear`, `resize`, `assign`), on a reallocation (the moved-from elements of a `vector`), in the destructor, wherever that runs, on a stack or in a sweep inside a dying managed object, where a destructor that reads its member `deque` (or a `queue` or a `stack` over one) finds every element intact. The collector never destroys a buffer or a block of a `deque`: it only frees one nothing refers to, runs nothing on it, and never needs to know how many elements it holds. A buffer is referred to only through a pointer to its first element: a `tracked_ptr` or reference to an element does not keep it, so once the container is gone such a pointer dangles, as in `std`. `clear()` keeps the capacity, like `std::vector`; `shrink_to_fit()` on an empty vector drops the buffer. A `vector` is three words (the buffer, the count, the capacity), a `dynamic_array<T>` two; the buffer's own header holds only its metadata and the capacity the size class granted.
- An element that holds a container destroys that container's elements inside its own destructor, so a value nested through containers (a tree whose children are a `sorted_set` of trees, a JSON-like value of vectors and maps) would take a level of frames per level of nesting: 10 000 levels are about 1 MB of stack, past a 512 KB thread. Each destruction of a container's elements (the destructor, `clear`, a move assignment) counts itself on its thread instead; below 16 levels that count is all it costs, and nothing changes. The destruction that finds 16 levels in progress destroys its elements with the count started again, and a destruction 16 levels under it hands the container's nodes or buffer, detached and left empty, to a list of that thread in a small managed record; the outer one runs the list, record by record, before it returns. The stack holds at most 32 levels of containers, every element is still destroyed on the same thread before the outermost destructor or `clear` returns, and nothing is left to the collector; only elements nested deeper than 16 levels die later than in `std`, after the destructor of the element that held them returns rather than inside it. A `vector` cleared that deep gives its buffer away with the elements (capacity 0 after `clear`). A `vector`, an `array`, a `deque` or a node container dying in a sweep inside a garbage object follows the same 16 levels on the sweeping thread, its list drained before that object's destructor returns, so a deep value held only by garbage needs no deep stack on the collector's threads either.
- `array<T, N>` keeps its elements inline, like `std::array`: an aggregate (`sgcl::array<sgcl::tracked_ptr<T>, 4> roots = {}`) with the tuple interface and costs nothing beyond the elements. `dynamic_array<T>` is a buffer whose size is fixed when it is created (`dynamic_array<T>(n)`, `dynamic_array<T>(n, value)`, from a range or an initializer list): the cheapest managed sequence, two words to hold, copied deeply and moved by handing the buffer over. `inplace_vector<T, N>` (C++26's) keeps up to `N` elements inside the object, in place, with no allocation: it destroys an element exactly when `std::inplace_vector` does and zeroes the slot of an element that may hold a tracked pointer, and a move leaves the source empty unless `T` is trivially copyable ([inplace_vector](inplace_vector/README.md)).
- Elements aligned beyond 16 bytes are not supported in buffers; `vector<bool>` is a plain vector of `bool`.
- Past `std`: `ordered_map` and `ordered_set` are the hash containers iterated in insertion order (Java's `LinkedHashMap` and `LinkedHashSet`): the same table with every node on one more list, `front` the oldest element and `back` the newest, `to_back` and `to_front` to move one, which makes a cache with an eviction order (LRU) two lines over the map ([ordered_map](ordered_map/README.md)).

### Text

A [string](string/README.md) is text that is kept, a [slice](slice/README.md) of characters, `string_slice`, a piece of
text with its owner; a [string_view](aliases.md) is the standard's `std::string_view` under the library's name, text
that is only read. `std::string` enters the library only through the constructors of a string. A
string and a text slice walk their characters by default and their code points by `begin<char32_t>()`, the
iterator of `runes()` ([string::begin](string/begin.md), [runes](runes/README.md)).

- **Text in.** A function that only reads a text, and whose result points into nothing of it, takes a
  `string_view`: two words and no owner, so a call pays no write barrier, whatever text it is given; a string and a
  text slice convert to it implicitly ([operator view_type](mixin/text/as_string_view.md)). A function whose result
  points into the text (a piece, a match, a range of segments) takes a `string_slice`; one that keeps the text takes
  a `const string&`: a string, or a slice of the whole of one, is kept as the same object, a piece, a literal, a
  `std::string` or another member of [family::text](family/text.md) (a class of the program's that declares the
  family) is made a string once at the call, and a `string_view` only by the copy the call spells, `string(sv)`. A
  `string_slice` always holds its owner: it is made of a `string` and of every other member of `family::text`,
  through its `as_slice()` — implicitly where that `as_slice()` is the member's own, by a spelled construction
  (`string_slice(t)`) where the class has none of its own (the provider's, or none and a string built of its
  `as_string()`), since a string may be built; a literal, a pointer, a `std::string_view` or a `std::string` makes
  none, and is read through a `string_view` or copied into a `string`, which a function whose result points into the
  text is then given (`string("…")`); `slice(nullptr)` does not compile. A `string_view` keeps the standard's
  promises instead: made of a pointer or an array it reads up to a NUL, so a null pointer is no text and an array
  without a NUL is read past its end. A `string` is made implicitly of a slice (the same object when the slice is the
  whole of a string, at any length, [constructor](string/string.md); a copy of the characters otherwise), of every
  other member of `family::text` (its `as_string()`, or a string of its slice) and of a `std::string` (a copy), so a
  parameter `const string&` takes those as they are; of a `string_view` only explicitly, `string(sv)`, a copy spelled
  at the call, as `std::string`'s constructor from a view is explicit: a view has no owner, so a function that keeps
  text is given `string(sv)`, and a lambda given to a hook that hands out a password or a token as a `string_view`,
  zeroed after the call, takes a `string_view`, never a `const string&`, which would keep an unzeroed copy.
- **A view** is valid while the memory it views is: a view of a temporary `std::string` to the end of the full
  expression. A `string_view` is a parameter, never a field, a member of a kept value or a capture of a deferred
  call; what keeps a view's text makes a `string` of it. A slice holds its owner, so it is kept as it is wherever a
  `tracked_ptr` may be (a field, a coroutine, another thread).
- **Text out.** What gives a piece of a string, `substr`, `trim`, `trim_left`, `trim_right`, `trim_prefix`,
  `trim_suffix` and the pieces of `split` and `fields`, returns a slice of the same string's object: no copy and no
  allocation, the whole string when there is nothing to cut (a string made of it is the same object, at any
  length), an empty slice without an owner when nothing is left. A piece keeps the whole object
  alive for as long as it lives, so a short piece kept for long is copied into a string of its own size,
  `string(piece)`. What builds text (`to_lower`, `replace`, `join`, `concat`, `+`) returns a `string`.
- **Bytes and elements in.** A function that only reads bytes or elements of contiguous memory takes a
  [span](aliases.md)`<const T>` (`span<const byte>`), the standard's view under the library's name, which every
  contiguous container of the library and of the standard converts to; a text gives its bytes by `as_span()`. One
  that keeps bytes takes the family and the span, `const req::declares<family::bytes> auto&`
  ([family::bytes](family/bytes.md): a `string`, a text slice, a `vector<byte>`, the other buffers of bytes, a
  class of the program's) and `span<const byte>`, as the constructor of a `string` from bytes does; one that keeps
  elements takes the family and the span the same way, `const req::declares<family::elements<T>> auto&`
  ([family::elements](family/elements.md): a `vector`, a `dynamic_array`, a slice, a class of the program's), its
  `as_slice()` kept with its owner, and `span<const T>`, copied into a `vector`. A span is never a field or a
  capture of a deferred call, and what goes to another thread is a slice.
- **One overload a text.** One set of overloads takes one of `string_view`, `string_slice` and `const string&` for
  an argument, never two, unless another argument tells the forms apart in every call:
  [regex::replace](../txt/regex/replace.md) takes `(text, with)` as two views beside `(text, f)`, the text a slice
  and a function, since a text is never a function. The one exception is the pair of a function whose result is
  a piece of its text, `f(const string&)` and `f(const string_slice&)`, the first passing a slice of the whole
  string to the second (a class with an `as_slice()` of its own is given as `f(x.as_slice())`). A function that
  keeps a text takes the one `const string&`: `split`'s separator, `decision::deny`'s reason and a `mapper`
  entry's name are taken so. A set that takes a text and bytes
  (`span<const byte>`) takes every text — a string, a text slice, a `std::string`, a literal, a
  `std::string_view` — by the text's bytes, through an overload of its own.
- **A `std::string`** compares with a string and a text slice exactly (`==`, `<=>`) and is looked up, in a map
  keyed by strings, as a string of the same characters is; `std::hash<std::string>` is not keyed, so a map of keys
  from outside is keyed by `string`.

## Pointers

| Pointer | Header | Description |
|---|---|---|
| [atomic\<H\>](atomic-handle/README.md) | `atomic.h` | the atomic of a handle's word (`string`, `io::file`, a channel): one word, compare-exchange by identity |
| [atomic\<T\>](atomic.md) | `atomic.h` | the atomic of the library: `std::atomic<T>` for every `T` but a `tracked_ptr` and a handle, which have specializations of their own |
| [atomic\<tracked_ptr\<T\>\>](atomic-tracked_ptr/README.md) | `atomic.h` | the lock-free atomic `tracked_ptr`: `load`, `store`, compare-exchange, `wait`/`notify`, no ABA |
| [atomic_ref\<H\>](atomic_ref-handle/README.md) | `atomic_ref.h` | the atomic view of a handle's word that is not declared atomic |
| [atomic_ref\<T\>](atomic_ref.md) | `atomic_ref.h` | the atomic view of a variable not declared atomic: `std::atomic_ref<T>` for every `T` but a `tracked_ptr` and a handle |
| [atomic_ref\<tracked_ptr\<T\>\>](atomic_ref-tracked_ptr/README.md) | `atomic_ref.h` | the atomic view of a `tracked_ptr` that is not declared atomic |
| [box\<T\>](box/README.md) | `box.h` | a value that lives anywhere, tracked pointers included: in place on a stack, in a managed object or a frame, in a managed object of its own elsewhere; a copy copies the value, the destructor destroys it at once; what an exception object, a `std` container or a global holds instead of the value |
| [box_ptr\<T\>](box_ptr/README.md) | `box_ptr.h` | a shared pointer that lives anywhere: a traced word on a stack, in a managed object or a frame (a cycle through it is collected), a root's cell elsewhere; one word; the pointer of a handle that may lie anywhere, `bad_expected_access`'s error |
| [root_ptr\<T\>](root_ptr/README.md) | `root_ptr.h` | a root for memory the collector does not trace (a global, a `std` container, a lambda on the heap), and inside a managed object the root by which an object nothing points to keeps itself alive until its work ends: a cell of a managed block under it, the `tracked_ptr` it holds its object by one step away; the pointer of an interpreter's handle table or a program's globals |
| [tracked_ptr\<T\>](tracked_ptr/README.md) | `tracked_ptr.h` | the pointer the collector follows: one word, a write barrier, no count; aliases, `type()`, `is<U>()`, `as<U>()`, `if_alive()` |
| [unique_ptr\<T\>](unique_ptr/README.md) | `unique_ptr.h` | what `make_tracked` returns: a `std::unique_ptr` to a managed object, deterministic until moved into a `tracked_ptr` |
| [weak_ptr\<T\>](weak_ptr/README.md) | `weak_ptr.h` | a pointer that does not keep its object alive, expired by the cycle that finds the object unreachable; compared and hashed by its object, alive or gone |

## Functions

| Function | Header | Description |
|---|---|---|
| [buggify](buggify.md) | `buggify.h` | a point that may fail on purpose in a deterministic simulation; a constant false without one |
| [buggify_value](buggify_value.md) | `buggify.h` | a knob: its normal value, or a simulation's choice for the run |
| [byteswap](byteswap.md) | `utility.h` | the bytes of an integer in the reverse order (C++23's `std::byteswap`) |
| [checked_add](checked_add.md), [checked_sub](checked_sub.md), [checked_mul](checked_mul.md), [checked_div](checked_div.md) | `utility.h` | the result of an integer operation when its type holds it, else nothing (Rust's `checked_*`, C23's `ckd_*`) |
| [checked_cast\<R\>](checked_cast.md) | `utility.h` | an integer or floating-point value in an integer type when the type holds it, else nothing |
| [convert](convert.md) | `float16.h` | many `float16` or `bfloat16` values to `float` and back at once, by the processor's vector conversions |
| [make_any](make_any.md) | `any.h` | an `any` holding a `T` made from the arguments in place |
| [make_tracked\<T\>](make_tracked.md) | `make_tracked.h` | creates an object on the managed heap |
| [saturating_add](saturating_add.md), [saturating_sub](saturating_sub.md), [saturating_mul](saturating_mul.md), [saturating_div](saturating_div.md) | `utility.h` | an integer operation whose result stops at the type's limits (C++26's `std::saturating_*`) |
| [saturating_cast\<R\>](saturating_cast.md) | `utility.h` | an integer in another integer type, or the limit nearest to it (C++26's `std::saturating_cast`) |
| [to_array](to_array.md) | `array.h` | an `array<T, N>` from a built-in array, its elements copied or moved |
| [to_underlying](to_underlying.md) | `utility.h` | the value of an enumeration in its underlying type (C++23's `std::to_underlying`) |
| [unreachable](unreachable.md) | `utility.h` | marks a place the program never reaches; a debug build stops there (C++23's `std::unreachable`) |

## Classes

| Class | Header | Description |
|---|---|---|
| [any](any/README.md) | `any.h` | `std::any`'s interface with a tracked pointer in a word of its own and an object with pointers in a managed node of its own |
| [bad_expected_access\<E\>](bad_expected_access/README.md) | `expected.h` | what `expected::value()` throws when it holds an error, the error inside |
| [bfloat16](bfloat16/README.md) | `float16.h` | a 16-bit float with float's range and 8 bits of precision (the weights of models); arithmetic in float, rounded back |
| [clock](clock/README.md) | `clock.h` | `clock::now()`, the library's time in one place: the steady clock's, or a test's `manual_clock`'s while one is installed; `time_point` |
| [collector](collector/README.md) | `collector.h` | `force_collect`, `terminate`, statistics and phase times, live objects and bytes by type, the memory limit |
| [config](config.md) | `config.h` | the compile-time constants and the `-D` macros that set them |
| [counting_iterator\<T\>](counting_iterator.md) | `range.h` | the iterator of `range(n)`: an integer whose `*` is the number, random access to `std::ranges` |
| [decision\<T\>](decision/README.md) | `decision.h` | what a hook decided about its subject: allow, deny with a reason and a code, or replace by a new value; one type for every module's replacing hooks |
| [duration](duration/README.md) | `duration.h` | a span of time: nanoseconds in 64 bits, Go's text both ways (`"1h30m"`, `parse`), `seconds()` and the other units, saturated arithmetic; converts from every integral `std::chrono` duration and into `std::chrono::nanoseconds` |
| [duration_error](duration_error/README.md) | `duration.h` | what `duration::parse` reports about text that is not a duration |
| [expected\<T, E\>](expected/README.md) | `expected.h` | `std::expected`'s interface (C++23) over a variant: the value and the error laid out apart |
| [field_list](field_list/README.md) | `field_list.h` | the description of a program's type by its fields, `describe(field_list&)`: the type's default view, read and written by every format; [field_list::field](field_list-field/README.md) the options of one |
| [field_options](field_options.md) | `mapper.h` | the options of an entry of a view or a mapper, by designated initializers: `{.required = true, .min = 0}` |
| [float16](float16/README.md) | `float16.h` | IEEE 754 binary16, a 16-bit float (half-precision images, GPU buffers); arithmetic in float, rounded back; the shortest text |
| [frame_ptr\<Promise\>](frame_ptr/README.md) | `coroutine.h` | the owner of a coroutine with a managed frame, which lives anywhere ([coroutines](coroutine.md)) |
| [function\<R(Args...)\>](function/README.md) | `function.h` | `std::function` and `std::move_only_function` whose closure may capture tracked pointers: the closure in a managed node of its own |
| [generator\<T\>](generator/README.md) | `generator.h` | a coroutine that `co_yield`s values, consumed with a range-for or `next()`, its frame managed; runs where it is called, no scheduler |
| [less\<T\>](less/README.md) | `less.h` | the order the library puts on elements and keys: `std::less<T>`, but a `char` as an `unsigned char`, the same on every platform; the default `Compare` of the ordered containers, transparent as `std::less` is |
| [managed_frame](managed_frame.md) | `coroutine.h` | the base of a promise whose coroutine frame is on the managed heap, its parameters and locals roots while the frame is held ([coroutines](coroutine.md)) |
| [mapper\<T\>](mapper/README.md) | `mapper.h` | a view that also writes: entries of members and setters (a setter may refuse), read by every format, `set`, `set_text`, `make` |
| [mapper_error](mapper_error/README.md) | `mapper.h` | why a view or a mapper did not read or write an entry |
| [mapper_view\<T\>](mapper_view/README.md) | `mapper.h` | a type's fields as named values, outside the type and as many times as needed: members, computed values, a value form; `mapper_view<T>()` is `describe`'s; given beside a value to every format |
| [move_only_function\<R(Args...)\>](move_only_function/README.md) | `function.h` | `std::move_only_function` whose closure may capture tracked pointers |
| [optional\<T\>, pair\<T1, T2\>, tuple\<Ts...\>](aliases.md) | `aliases.h` | the `std` types under the library's names: they hold a tracked pointer correctly as they are, one value per place |
| [range\<It\>](range/README.md) | `range.h` | a pair of iterators as a range (what `equal_range` hands back, made iterable) and the integers of `range(n)`, `range(first, last)`; for a range-for and `std::ranges` |
| [slice\<T\>](slice/README.md) | `slice.h` | the elements of a contiguous range and the managed object they lie in, held: `s.as_slice(pos, n)`, the pieces of `split`, `v.as_slice()`, a reader's lines; `string_slice` with the text interface |
| [stacktrace](stacktrace/README.md) | `stacktrace.h` | the frames of the calling thread, as C++23's `std::stacktrace`; names, files and lines read by the library's own DWARF reader |
| [stacktrace_entry](stacktrace_entry/README.md) | `stacktrace.h` | one frame: its address, function, image, source file and line |
| [string](string/README.md) | `string.h` | an immutable string on the managed heap: one word, shared by copying, compared and hashed by its contents, no destructor; `split`, `join`, `trim`, `replace` as Go's `strings` has them; UTF-8, with `runes()`, a `char32_t` as a character and Unicode's case and white space |
| [thread](thread/README.md) | `thread.h` | `std::thread` with the callable and the arguments in a managed node of their own: a `tracked_ptr` captured by value as in a `function`; `sgcl::this_thread` is `std::this_thread` |
| [unexpected\<E\>](unexpected/README.md) | `expected.h` | the error an `expected` is made from: `return unexpected(e);` |
| [utf8, unicode, runes](utf8/README.md) | `utf8.h`, `unicode.h` | the encoding (`decode`, `encode`, `count`, `valid`), the code point's case and white space (`to_lower`, `is_space`, `equal_fold`, from generated tables), the code points of a text as a range of the library |
| [variant\<Ts...\>](variant/README.md) | `variant.h` | `std::variant`'s interface with the tracked pointers in a word of their own, apart from the data of the other alternatives |

## Sequences and associative containers

| Container | Header | `std` counterpart |
|---|---|---|
| [array\<T, N\>](array/README.md) | `array.h` | `std::array`, with the braces of an aggregate and the mixins of a range |
| [deque\<T\>](deque/README.md) | `deque.h` | `std::deque` |
| [dynamic_array\<T\>](dynamic_array/README.md) | `dynamic_array.h` | a count fixed at creation in a managed buffer that never moves: Java's `new T[n]`; the rings of the channels |
| [flat_map\<Key, T, Compare\>](flat_map/README.md) | `flat_map.h` | `std::flat_map` (C++23): two sorted vectors, a binary search over contiguous keys |
| [flat_multimap\<Key, T, Compare\>](flat_multimap/README.md) | `flat_map.h` | `std::flat_multimap` (C++23) |
| [flat_multiset\<Key, Compare\>](flat_multiset/README.md) | `flat_set.h` | `std::flat_multiset` (C++23) |
| [flat_set\<Key, Compare\>](flat_set/README.md) | `flat_set.h` | `std::flat_set` (C++23): one sorted vector |
| [forward_list\<T\>](forward_list/README.md) | `forward_list.h` | `std::forward_list` |
| [inplace_vector\<T, N\>](inplace_vector/README.md) | `inplace_vector.h` | `std::inplace_vector` (C++26): up to `N` elements inside the object, no allocation |
| [list\<T\>](list/README.md) | `list.h` | `std::list` |
| [map\<Key, T, Hash, KeyEqual\>](map/README.md) | `map.h` | `std::unordered_map` |
| [multimap\<Key, T, Hash, KeyEqual\>](multimap/README.md) | `multimap.h` | `std::unordered_multimap` |
| [multiset\<Key, Hash, KeyEqual\>](multiset/README.md) | `multiset.h` | `std::unordered_multiset` |
| [ordered_map\<Key, T, Hash, KeyEqual\>](ordered_map/README.md) | `ordered_map.h` | `map` iterated in insertion order: Java's `LinkedHashMap`; `front`, `back`, `to_back`, `to_front` |
| [ordered_set\<Key, Hash, KeyEqual\>](ordered_set/README.md) | `ordered_set.h` | `set` iterated in insertion order: Java's `LinkedHashSet` |
| [priority_queue\<T, Container, Compare\>](priority_queue/README.md) | `queue.h` | `std::priority_queue` |
| [queue\<T, Container\>](queue/README.md) | `queue.h` | `std::queue` |
| [set\<Key, Hash, KeyEqual\>](set/README.md) | `set.h` | `std::unordered_set` |
| [sorted_map\<Key, T, Compare\>](sorted_map/README.md) | `sorted_map.h` | `std::map` |
| [sorted_multimap\<Key, T, Compare\>](sorted_multimap/README.md) | `sorted_multimap.h` | `std::multimap` |
| [sorted_multiset\<Key, Compare\>](sorted_multiset/README.md) | `sorted_multiset.h` | `std::multiset` |
| [sorted_set\<Key, Compare\>](sorted_set/README.md) | `sorted_set.h` | `std::set` |
| [stack\<T, Container\>](stack/README.md) | `stack.h` | `std::stack` |
| [vector\<T\>](vector/README.md) | `vector.h` | `std::vector` |

The questions, the order and the writes of a range (`contains`, `index_of`, `find_if`, `sort`, `reverse`, `min`, `for_each`...) are members of every container that iterates, from the one provider of the ranges, [mixin::container_ops](mixin/container_ops/README.md), and `==` and `<=>` from [mixin::comparable](mixin/comparable/README.md) ([the mixins](mixin/README.md)), and every container declares its families in one line ([the families](family/README.md)); the maps read by their key through [mixin::lookup](mixin/lookup/README.md). The adapters iterate as no range does and
declare [family::container_adapter](family/container_adapter.md) instead, with its `empty` and `size` from
[mixin::container_adapter](mixin/container_adapter/README.md), and a function
takes any of them as `const req::declares<family::container_adapter<>> auto&`: their `pop` removes the next element and returns nothing,
and never waits, where the queues of [concurrent](../concurrent/README.md) wait in `pop` for an element and return
it, a family of their own ([concurrent::family::queue](../concurrent/family/queue.md)).

## Weak containers

| Container | Header | Description |
|---|---|---|
| [expiry_queue\<T\>](expiry_queue/README.md) | `expiry_queue.h` | the expired weak pointers of the objects it watches, handed out on the thread that reads the queue once the objects are gone |
| [weak_map\<Key, T\>](weak_map/README.md) | `weak_map.h` | values attached to objects the map does not keep alive: keyed by the object, an entry dies with it |
| [weak_multimap\<Key, T\>](weak_multimap/README.md) | `weak_map.h` | the same with several values per object |
| [weak_set\<Key\>](weak_set/README.md) | `weak_set.h` | a set of objects it does not keep alive |

`weak_map`, `weak_multimap`, `weak_set` and the two of concurrent declare
[family::weak_container](family/weak_container.md), with its `contains` from
[mixin::weak_container](mixin/weak_container/README.md), and a function takes any of them as
`const req::declares<family::weak_container<>> auto&`; `expiry_queue` is not one.

## Views and algorithms of ranges

The views and the algorithms of the standard library's ranges and the ones C++23 adds, for the library's C++20:
each C++23 item the standard's when the build has it, the library's own otherwise (DESIGN 528). Included apart
from `sgcl/core.h`, by `sgcl/core/ranges.h`.

| Namespace | Header | Description |
|---|---|---|
| [ranges](ranges/README.md) | `ranges.h` | the standard's algorithms, `ranges::to` (a container made of a range), `contains`, `contains_subrange`, `starts_with`, `ends_with`, `find_last`, the folds, `iota` |
| [views](views/README.md) | `ranges.h` | the standard's views and `enumerate`, `zip`, `zip_transform`, `adjacent`, `pairwise`, `adjacent_transform`, `chunk`, `slide`, `chunk_by`, `stride`, `join_with`, `cartesian_product`, `repeat`, `as_const`, `as_rvalue` |

## Multidimensional views

C++23's `<mdspan>` and C++26's `submdspan` and `dims`: the standard's own where the build has them, the library's
own otherwise (DESIGN 528, 611); and the library's own `mdslice`, which holds its elements' owner. Included apart
from `sgcl/core.h`, by `sgcl/core/mdspan.h`.

| Class | Header | Description |
|---|---|---|
| [default_accessor\<T\>](default_accessor/README.md) | `mdspan.h` | the accessor of a plain pointer: `p[i]` |
| [dextents\<IndexType, Rank\>](dextents.md), [dims\<Rank, IndexType\>](dims.md) | `mdspan.h` | the extents of `Rank` dimensions, every one given at run time |
| [extents\<IndexType, Extents...\>](extents/README.md) | `mdspan.h` | a multidimensional index space: each extent static or given at run time |
| [full_extent_t](full_extent_t.md) | `mdspan.h` | the slice of a whole dimension, `full_extent` |
| [layout_left](layout_left.md), [layout_right](layout_right.md), [layout_stride](layout_stride.md) | `mdspan.h` | column-major, row-major, and strides of one's own: an index to an offset |
| [mdslice\<T, Rank\>](mdslice/README.md) | `mdspan.h` | a slice seen as a multidimensional array, holding its owner: returned, kept in managed objects, given to the compiled library |
| [mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](mdspan/README.md) | `mdspan.h` | a view of elements as a multidimensional array (C++23) |
| [strided_slice\<OffsetType, ExtentType, StrideType\>](strided_slice.md) | `mdspan.h` | the slice of every n-th index of a range |
| [submdspan](submdspan.md), [submdspan_extents](submdspan_extents.md) | `mdspan.h` | a view of a part of an `mdspan`, and its extents (C++26) |
| [submdspan_mapping_result\<LayoutMapping\>](submdspan_mapping_result.md) | `mdspan.h` | a part's mapping and offset: the customization point of a layout |

## Immutable containers

A module of their own, in the namespace `sgcl::immutable` and the directory `sgcl/immutable/`, with a [README](../immutable/README.md) that is their guide (the model: every operation a new version sharing all but the path it changed; the state of a program as a value): [immutable::vector](../immutable/vector/README.md), [immutable::list](../immutable/list/README.md), [immutable::map](../immutable/map/README.md), [immutable::set](../immutable/set/README.md), and their [benchmarks](../immutable/benchmarks.md) against immer and `std`.

## Mixins

The providers: the bases a container of the library derives for the shared code of a family, and the members
each gives it ([the mixins](mixin/README.md), `namespace sgcl::mixin`). A provider declares nothing; the families
are declared in the class's `families` line.

| Mixin | Header | Description |
|---|---|---|
| [comparable\<D, T\>](mixin/comparable/README.md) | `mixin/comparable.h` | `==` and `<=>` between two containers, by the elements, in the element's category; a class's own operator wins |
| [container_adapter\<D\>](mixin/container_adapter/README.md) | `mixin/container_adapter.h` | an adapter of `std` over a container of the library: `empty`, `size` |
| [container_ops\<D, T\>](mixin/container_ops/README.md) | `mixin/container_ops.h` | the one provider of the ranges: the questions asked of the elements (`contains`, `index_of`, `find_if`, `count_of`, `min`, `max`, `for_each`), the order of the whole range (`is_sorted`, `binary_search` and `lower_bound` but on a hash container, `sort`, `sort_by`, `stable_sort`) and the writes (`fill`, `reverse`), the path chosen by the iterator |
| [lookup\<D\>](mixin/lookup/README.md) | `mixin/lookup.h` | a map read by its key: `get`, `try_get`, `value_or`, `contains_key`, `keys`, `values` |
| [text\<D, CharT, Traits\>](mixin/text/README.md) | `mixin/text.h` | the provider of `family::text`: the form of the contract the class lacks, `is_string`, `as_span`, the read side of `std::string_view` and the comparisons, for `string`, `slice<const CharT>` and a class of the program |
| [weak_container\<D\>](mixin/weak_container/README.md) | `mixin/weak_container.h` | a container of objects held by weak pointers: `contains` of an object |

## Families

The families a class declares in one line, `using families = sgcl::families<…>;`, and a function asks for through
`req::declares` ([the families](family/README.md), `namespace sgcl::family`; `families` and `family_traits` in
`namespace sgcl`). A kinded family carries the element type, `family::contiguous<char>`.

| Family | Header | Description |
|---|---|---|
| [bidirectional\<T\>](family/bidirectional.md) | `family.h` | a range walked backwards as well; implies `enumerable` |
| [bytes](family/bytes.md) | `family.h` | an object that gives its bytes, living as long as it does: `as_span()`; a byte slice, the buffers of bytes, every text |
| [container_adapter\<T\>](family/container_adapter.md) | `family.h` | an adapter of `std` over a container of the library: `push`, `pop`, `empty`, `size` |
| [contiguous\<T\>](family/contiguous.md) | `family.h` | a range whose elements lie next to each other in memory; implies `random_access` |
| [elements\<T\>](family/elements.md) | `family.h` | an object that gives its elements with their owner: `as_slice()`; the contiguous containers and `slice` |
| [enumerable\<T\>](family/enumerable.md) | `family.h` | a range of the library: walked from `begin()` to `end()` |
| [error](family/error.md) | `family.h` | an error of the library, the `E` of its `expected`: `message()` |
| [immutable\<T\>](family/immutable.md) | `family.h` | a range that never changes: every change a new one; implies `enumerable` |
| [lookup\<T\>](family/lookup.md) | `family.h` | a map read by its key; implies `enumerable` |
| [ordered\<T\>](family/ordered.md) | `family.h` | a range with an order the program asks about and makes; implies `enumerable` |
| [random_access\<T\>](family/random_access.md) | `family.h` | a range whose elements are reached by position; implies `bidirectional` |
| [sequence\<T\>](family/sequence.md) | `family.h` | a range whose elements may be written in place; implies `enumerable` |
| [text](family/text.md) | `family.h` | an object that gives its characters, UTF-8: `as_string()` or `as_slice()`, the provider `mixin::text` derives the other; a `string`, a text slice, a class of the program's; implies `bytes` |
| [weak_container\<T\>](family/weak_container.md) | `family.h` | a container of objects held by weak pointers: `count`, `contains`, `sweep` |

## Requirements

The concepts a parameter of a function asks for ([req](req/README.md), `namespace sgcl::req`).

| Requirement | Header | Description |
|---|---|---|
| [comparable](req/comparable.md) | `req.h` | a value with an order: `<=>`, or `<` alone |
| [declares](req/declares.md) | `family.h` | a member of a family: `T` lists `F`, directly or by implication, and meets its contract |
| [equatable](req/equatable.md) | `req.h` | a value with `==` |
| [handle](req/handle.md) | `atomic.h` | a public type of one tracked word to the object inside it |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [fault](fault.md) | `buggify.h` | the classes of faults a simulation may inject: a short read, an EIO, a reset, a late timer... |
| [mapper_error::reason](mapper_error-reason.md) | `mapper.h` | why a view or a mapper did not read or write an entry: no such entry, read or written only, a mismatch of type or range, refused, no text |
| [rounding](rounding.md) | `rounding.h` | how a number is rounded to fewer digits: half-even, half-up, half-down, up, down, ceiling, floor, or not at all; one enumeration for math's decimal and big_float and txt's locale formatting |
| [verdict](verdict.md) | `decision.h` | the outcome of a hook's decision: allow, deny or replace |

## Constants

| Constant | Header | Description |
|---|---|---|
| `from_range` | `core.h` | of type `from_range_t`: tells a container's constructor that its argument is a range whose elements it takes, `vector<int>(from_range, r)`, as C++23's `std::from_range` (the standard's own when the build has it); the one spelling of the range constructor on every container of core and of immutable and on `basic_string`, whose elements must convert to the container's implicitly; the containers of concurrent take a range as `C(r)` |
| `dynamic_extent` | `mdspan.h` | an extent given at run time, in `extents<int, 3, dynamic_extent>`: `std::dynamic_extent` |
| `full_extent` | `mdspan.h` | of type [full_extent_t](full_extent_t.md): the slice of a whole dimension in [submdspan](submdspan.md) |
| `sorted_equivalent` | `sorted_tags.h` | of type `sorted_equivalent_t`: tells a constructor or an `insert` of [flat_multimap](flat_multimap/README.md) or [flat_multiset](flat_multiset/README.md) that its source is sorted by the keys already, equal ones allowed, so it is taken without a sort (C++23's `std::sorted_equivalent`; not checked in a release build, asserted in a debug one) |
| `sorted_unique` | `sorted_tags.h` | of type `sorted_unique_t`: the same for [flat_map](flat_map/README.md) and [flat_set](flat_set/README.md), the keys sorted and unique (C++23's `std::sorted_unique`) |

## See also

- [Benchmarks](benchmarks.md): the containers, `string` and `weak_ptr` against `std`, Go and Java
- [The garbage collector](../../garbage_collector/README.md): how the engine works, its diagnostics and
  benchmarks
- [The modules](../README.md)
