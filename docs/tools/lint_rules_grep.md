# The text-pattern lint of the rules

`tools/lint_rules_grep.py` reads the source of `sgcl/`, `src/`, `tests/`, `benchmarks/` and the pages of `docs/`
(the `cpp` blocks of a page for E6 and S8, the whole page for S7) and reports what breaks one of twenty-nine rules
of RULES sections 3 to 6 whose breach is a form of the text: a name, a keyword, an include line, a call with a constant
argument, the first lines of a file, the members of a class. It compiles nothing and builds no syntax tree: each code
is a regular expression over a line, a declaration, a class's body or a file (DESIGN 898, 900, 1043), and four of
them join two files: E13 and R2 what a header of `sgcl/` declares with what a source of `src/` defines, I12 the asm
labels of a header with the tests of `tests/` that hold them, I14 the include lines of the headers of `sgcl/`. The rules that need the compiler's view of types and
calls are the [rules lint](rules_lint.md)'s.

Comments, string literals and character literals are not code: the codes read them as blanks, so a word in a comment
or a literal is never a finding. A `'` right after a digit or a letter is a digit separator (`1'000`, `0xFF'FF`) and
opens no character literal, except after the prefixes `u8`, `u`, `U` and `L` (`L'x'`). Eight things read the text as
it is written:

- I8 reads the comment block a file starts with;
- I7 and I10 read the path of an `#include` from its line (in `"../core/x.h"`, the string is the finding), once
  the blank text has shown that the `#include` is code and not part of a comment;
- S7 reads the whole text of a file of `sgcl/`, `src/`, `tests/`, `benchmarks/` or `docs/`, comments and the prose of
  the pages included, since a comment or a sentence that names a type names it as code does;
- I12 reads the literal of an asm label, and the string literals of a test that name a symbol, a name quoted in a
  comment of the test included;
- I13 reads the `"C"` after an `extern`, and, as I12 does, the literal of an asm label, whose symbol its message
  names;
- L2 reads the string literals of a test, the target a client dials, and the code after them from the blank text;
- Q1 reads the string literals of a line of a test or a benchmark together, the command a time cap is spelled in;
- a mark is read in its comment.

Every code but H2, P3, O1, G5, I11, W6, I12, I13, L2, I14 and Q1 is a gate code: a finding that the baseline does not hold
and no mark excuses fails the run. H2, P3, O1, G5, I11, W6, I12, I13, L2, I14 and Q1 are information codes (DESIGN 1050,
1025, 1091, 1149, 1228, 1231, 1482, 1506, 1596): a new code enters as information and becomes a gate code only after its rows have been read
against the rule's purpose and the owner has seen their count by kind; P3 and O1 entered with no finding over the tree,
their gate the owner's decision, G5, I11 and W6 with the nine rows listed [below](#running-it), I12 with none, the 45
declarations of macOS it found now held by their tests and its labels of other systems marked, and I13 with none, the 20
names of the 12 rows it found renamed and its 3 rows, the blocks of Windows, marked, and L2 with none, 68 of the 100
rows it found in 28 files of `tests/` respelled to the listener's address and its 32 rows, the places whose point is the
name or that dial no listener of the test, marked, and I14 with the 17 rows [below](#running-it), and Q1 with none, the twelve places of `tests/` that capped a
program with perl's alarm moved to `tests/common/capped_run.h` and its one row, the test that runs the old form to show
what it leaves, marked. Their findings are
printed and counted, never frozen in the baseline and never new, and they leave the exit status alone.

## What it checks

| Code | Rule | What it reports | Where |
|---|---|---|---|
| S6 | RULES 4, DESIGN 462, 901, 1252 | The name `interface`, `near` or `far` anywhere in code: the Windows headers define them as object-like macros, so a header that uses one as a name breaks a program that includes them first. `min` and `max` follow std and assume `NOMINMAX`, and are not reported. The name `unix` or `linux` anywhere in code, a parameter's included, in `sgcl/`, `src/`, `tests/` and `benchmarks/`: a compiler predefines both as object-like macros in a GNU dialect (`-std=gnu++20`, CMake's default) on Linux, so a file that uses one as a name does not compile there, a program's including a public header and the library's own sources and tests alike; the message names this cause apart from the Windows headers'. `interface`, `near` and `far` are read in `sgcl/` alone, a matter of public headers. They are the predefined names without a leading underscore on the supported targets and dialects (the Apple targets' `TARGET_OS_*` and mingw's `WIN32`, `WIN64`, `WINNT` are upper case, which no public name is); `__linux__` and `__unix__` are other names, and a directive is not read | `sgcl/`; `unix` and `linux` also `src/`, `tests/`, `benchmarks/` |
| S7 | RULES 4, Text in; DESIGN 978, 979 | The slice of `const char` written out in full, in code, in a comment or on a page, in the spaced form and in the form a page's table escapes too: a piece of text is spelled `string_slice`, the alias declared beside `slice`'s forward declaration in `sgcl/core/family.h`. The alias's own definition line (`using string_slice = …;`) is the one place the type is written out. `slice<const CharT>` of a template over the character type, `slice<char>`, `slice<const byte>` and the slices of other element types are other types and are not reported | `sgcl/`, `src/`, `tests/`, `benchmarks/`, `docs/` |
| S8 | RULES 4, Types; DESIGN 1043, 1049 | A `detail` type a program would have to name: using the library never requires the `detail` namespace, and a public function takes and returns a detail type's public name, never the detail type directly. In a header of `sgcl/` outside `detail/` and outside a detail namespace: a public function — free, a member, a constructor, an operator, a conversion operator, whose type counts as its result — whose parameter or result, a trailing result too, spells `detail::` (`detail::Iter begin() const;`). A public constructor from a detail tag (`detail::FromWord`) is one: such constructors are private. In a header under `detail/`: a public type (a class, an enumeration, an alias) declared at the scope of a namespace of `sgcl` that is no detail one, since public types are declared in public headers. On a page: a `cpp` block that is no program (a page's signatures) showing such a function; the pages of `docs/tools/` are not read, and a program that names `detail::` is a finding of [lint_docs](lint_docs.md). The forms it leaves out are listed under the table | `sgcl/`, `docs/` |
| E6 | RULES 4, DESIGN 234 | A deleted overload whose one parameter is `bool` (`T(bool) = delete`, `operator=(bool) = delete`): a string literal converts to `bool` before any user-defined conversion, so the overload captures `T("text")`. The library's form is `template<std::same_as<bool> B> T(B) = delete;` | `sgcl/`, `src/`, the `cpp` blocks of `docs/` |
| E10 | RULES 4 | The keyword `virtual`: allowed only with a strong reason, which the line's mark gives | `sgcl/`, `src/` |
| E11 | RULES 4 | `typeid(…)` compared with `==` or `!=`: a shared library gives a type one `type_info` per image, so the library compares types with `detail::same_type` | `sgcl/`, `src/` |
| E12 | RULES 4, Errors; DESIGN 1001 | A public function whose name starts with `verify`, `open` or `release`, declared without `[[nodiscard]]`: a verification, an open or a release whose result is dropped is a hole. Read at the scope of a namespace that is not a detail one and in a class's public and protected parts, a declaration or a definition. Not reported: a function returning `void`, a deleted overload, a private member, a call, a constructor's initializer, the definition of a qualified name outside its class (`sealer::open`, declared with the attribute in the class), a name that only contains the word (`reopen`, `unverified`) | `sgcl/` |
| E13 | RULES 4, Errors; DESIGN 1043 | The `message()` of an error type (a class declaring `family::error`), inline in its header or out of line in `src/`, that appends or returns a text member of the class — a `string`, `string_view`, `string_slice`, a container of them — outside the library's escaping helpers `escape_controls` and `append_escaped_controls`, at any depth of the calls around it: text from outside goes into an error message through `detail::escape_controls`, which keeps valid UTF-8 and writes as `\xHH` what a terminal or a log would act on (control characters, the controls of bidirectional text, line and paragraph separators) and bytes that are not UTF-8. A container member walked by a range-for (`for (const auto& n : _names)`) is no append itself: its loop variable is read as the member is, from the loop on, so an element appended outside a helper is reported and one escaped is not. A `const char*` member is the library's own literal, and asking a member's `size()` or `empty()` appends nothing; neither is reported. A module's own escaping function is no helper of the library: the message stays reported, and RULES 5 asks for the library's | `sgcl/`, `src/` |
| B3 | RULES 5, Bytes | `copy_bytes`, `fill_bytes` or `move_bytes` whose length is a constant — `sizeof` of any type, a literal, products and sums of them, through a cast or not: a fixed width stays `memcpy`/`memset`, an instruction rather than a call. `bytes.h` and `bytes.cpp` are not read | `sgcl/`, `src/` |
| I4 | RULES 5, DESIGN 452 | `SGCL_NO_SANITIZE` (or a `no_sanitize` attribute) and a forced inline (`SGCL_INLINE_HOT`, `SGCL_ALWAYS_INLINE`, `always_inline`, `__forceinline`) on one declaration: the inlining cancels the caller's exclusion | `sgcl/`, `src/` |
| I6 | RULES 5 | An `inline` variable that is neither `constexpr` nor const itself, at namespace scope or as a static data member: one copy per image in the shared build; such state has one definition in the library, `extern constinit` in a `.cpp`. A hook is a variable too: a pointer to a function (`inline void (*hook)(int)`) and an object of a class template (`inline std::function<void()> on_x;`, `inline std::atomic<void (*)(int)> hook{};`) are read with their template arguments and the pointer's declarator set aside. A `const` among template arguments (`std::atomic<const T*>`) is the argument's and leaves the object written. A registration trigger (`inline Registration registration{&table};`, an object whose constructor links a node into a registry the library defines once, DESIGN 605) is not reported | `sgcl/` |
| I7 | RULES 5, DESIGN 1024 | An `#include` of a header of the repository that is quoted or relative to the including file (`"../core/x.h"`, `"sgcl/core/x.h"`), or of a file of `src/` in a public header: every header of the repository is included by its path from the root in angle brackets (`<sgcl/core/x.h>`) | `sgcl/`, `src/`, `tests/`, `benchmarks/` |
| I8 | RULES 5, DESIGN 281, 1181 | A C, C++ or Objective-C file, or a fragment the library includes (`.inc`, which no other code reads), whose leading comment block (the `//` lines before its first other line, blank lines and a byte order mark skipped) lacks `// SGCL: a C++20 application platform`, a copyright line or an `// SPDX-License-Identifier:` line. A file of data under its own licence (an SPDX line other than `Apache-2.0`) needs no copyright line: its copyright stands in NOTICE and `licenses/` | `sgcl/`, `src/`, `tests/`, `benchmarks/` |
| I9 | RULES 5, DESIGN 132 | Two base classes of one class on one line, or its `mixin::` bases out of the alphabetical order of their names | `sgcl/`, `src/` |
| I10 | RULES 5, Platform headers; DESIGN 306, 496, 501, 1043 | In a header of `sgcl/`: a Windows SDK header (`<windows.h>`, `<bcrypt.h>`, `<winsock2.h>`, …) or an Apple framework's (`<CoreFoundation/…>`); in a header of `sgcl/` outside `detail/`, every other system header too, an angled name ending in `.h` that lies outside `sgcl/`, `src/` and `tests/` (`<unistd.h>`, `<sys/inotify.h>`), and a quoted name that resolves to no file of the tree (`"unistd.h"`, which the compiler then finds on the system's path), read as the angled one: POSIX and libc headers may stay in detail, and a public header declares what it needs. The compiler's own intrinsics headers (`<arm_neon.h>`, `<emmintrin.h>`, `<immintrin.h>`, …), the same on every system, are not reported, nor are the standard library's headers, which have no `.h`. In `sgcl/` and `src/`: `<termios.h>` and `<sys/ioctl.h>`, which leak short macros, and a call of `fork()` or `vfork()`, `::fork()` too. A member (`x.fork()`), a name a class qualifies (`Job::fork`) and a declaration (`int fork();`) are not calls. No file is exempt: the one exception RULES names, `pty::start` on macOS, forks in `src/io/exec.cpp`, and its two lines stand in the baseline | `sgcl/`, `src/` |
| N2 | RULES 5, Names | A type or an alias declared at the scope of a `detail` namespace whose name is not PascalCase (an initial capital and no `_` before a small letter), in `sgcl/` and `src/`; in `sgcl/` also a public function named `get_…` (std's protocol names such as `get_return_object` and `get_if` aside) and a `#define` of a macro not spelled `SGCL_` in capitals | `sgcl/`, `src/` |
| X2 | RULES 6, DESIGN 31, 456 | `alignas(64)` on data that is written, and `hardware_destructive_interference_size`: fields written by different threads are padded with `config::cache_line_size`, 128 bytes on Apple. `alignas(64)` of a `constexpr` table or of an object that is itself `const` aligns loads and pads nothing, and is not reported. A `const` among template arguments (`alignas(64) std::atomic<const T*> p;`) or before a `*` (`alignas(64) const char* cursor;`) leaves the object written, and is reported | `sgcl/`, `src/` |
| H2 | RULES 4, Shape of types; DESIGN 1043 | A public class whose only non-static data member is one `tracked_ptr`, however named (`_s`, `_state`, `_impl`), and that lacks a part of the handle protocol: `friend struct detail::HandleWord;`, the two `_handle_word()` (the const one and the other), the constructor from `detail::FromWord`, `==` (in the class, through a defaulted `<=>`, or declared beside the class in its header), and `explicit operator bool` where the default constructor leaves the word empty (`= default`, an empty body or an implicit one, the word without an initializer). One finding per class, at its name, naming every part it lacks. A public class is one outside a detail namespace and outside `detail/`, nested only in the public or protected part of a class; a class template is read too. An information code: a class holding one tracked word may be a value rather than a handle, so the list goes to the cross-module review of DESIGN 1029 and fails no run | `sgcl/` |
| R2 | RULES 3.13; DESIGN 1043, 1036 | A public handle, a class of H2's shape whether or not it has the protocol, that declares no public `close()` while the destructor of its state calls `::close`, `close`, `closedir`, `munmap`, `dlclose`, `CloseHandle`, `UnmapViewOfFile`, `FindClose` or `request_stop`: a public type holding a system resource releases it explicitly, never at its collection. `close` is the system call alone (`::close(fd)`, `close(fd)`): a member's `close()` (`x.close()`, `p->close()`) is the member's own, a channel's or a queue's, and is no release of a system resource. The destructor may stand in the state's class or out of line, in `sgcl/` or in `src/` | `sgcl/`, `src/` |
| P3 | RULES 3.5; DESIGN 1019 | A temporary `tracked_ptr<void>(x)` or `tracked_ptr<const void>(x)` with an argument, written at a use (a call's argument, a return, an initializer, a conditional's branch): a `tracked_ptr` of any type is seen as a `const tracked_ptr<const void>&` (and a non-const one as a `tracked_ptr<const void>&`) through its conversion operators, the same word, so the object itself is passed and no copy is made with its barrier and registration. Not reported: no argument or `nullptr` (a null), `this` and `&x` (made from a raw pointer), a placement `new` building one in place, a function pointer's type (`tracked_ptr<void> (*)(…)`), and so a dereference `(*p)`, which reads as that declarator | `sgcl/`, `src/` |
| O1 | RULES 5, Checks; DESIGN 1091 | In net, a span of time added to a point in nanoseconds as a plain sum: a binary `+` or `+=` whose other side is `d.nanoseconds()` at the end of a postfix operand (`now + s->cfg.timeout.nanoseconds()`, `until += o.items[i].fail_timeout.nanoseconds()`), `d.nanoseconds()` followed by a binary `+`, or `+ std::chrono::nanoseconds(d)`. A span a program or a peer sets may be `duration::max()`, and the sum then overflows (undefined; in practice a point in the past, so a limit meant as none fires at once); the sum goes through net's saturating helper (`deadline_after`, `deadline_or_none` of `src/net/detail/deadline.h`), whose own file is not read. The sum is reported as the text spells it, whatever follows the span (`now + d.nanoseconds() / 1000`, `now + d.nanoseconds() * 2`: the sum stands and may overflow). A `time_point` plus a `duration` saturates by itself and is not reported, nor a difference, a product or a quotient with no `+` beside the span (`2 * d.nanoseconds()`, `d.nanoseconds() * 2 + now`), a comparison or a unary `+`. An information code | `sgcl/net/`, `src/net/` |
| G5 | RULES 5, The group rules; DESIGN 1040, 1098, 1102 | A server's cap of its connections with no client's share of it: a class of a header of `sgcl/` outside `detail/` and outside a detail namespace whose public part declares a field `max_connections` (initialized by `=`, by braces or not at all) and whose own body declares no `max_connections_per_address`, so one address may take every connection where a store any client's requests fill has a per-client share of its cap. Reported at the field. One body at a time: a nested struct is a class of its own, whatever its enclosing class declares, and a share under another name (`max_connections_per_user`, which counts a user name, not an address) is none. A parameter named `max_connections`, a private field and a `static const` or `static constexpr` member, `const` before the type or after it (`static size_t const max_connections`), a constant of the class and no field, are not reported; a `static` member that is no constant is. An information code | `sgcl/` |
| I11 | RULES 5, The compiled library; DESIGN 1107 | A function-local `static` whose specifiers hold neither `const` nor `constexpr`, before the type or after it, in a function body a header holds (`.h`, `.hh`, `.hpp`, `.hxx`, `.inl`, `.ipp`): an inline function, a template, a member defined in its class. Every image that compiles the function — the shared library, a test that includes the header, a program — holds its own copy, so state meant to be one (a pool, a hub, a memo) is one per image; it is defined once in a `.cpp` of the library. A `static constinit` or `static thread_local` one is reported too. Not reported: a `static constexpr` or `static const`, `const` before the type or after it (`static int const j`; two copies hold the same value), though a `const` inside a template's arguments (`static array<int const*, 2>`) or after a pointer's `*` (`static int* const* p`) is no specifier of the declaration and the `static` is reported, a static data member (I6's in `sgcl/`), a `static` at a namespace's scope, a `.cpp` file, and a function declared `SGCL_VISIBLE`, whose one definition the images share by its default visibility (the engine's form, `object_pool_allocator_base.h`, `page_info.h`). Reported at the `static`. An information code | `sgcl/`, `src/` |
| W6 | DESIGN 1120, 1123 | A lock taken by a loop that only pauses: a `while`, a `for` (its condition, the middle of its head) or a `do … while` whose condition is an exchange of a constant alone (`w.exchange(true)`, `f->exchange(Locked) == Locked`, negated or compared with a constant), or a negated compare-exchange whose expected value the body sets back to a constant (`!w.compare_exchange_weak(e, 1)` with `e = 0;`), and whose body holds nothing but pauses (`spin_pause()`, `_mm_pause()`, `__builtin_ia32_pause()`, `__yield()`, `cpu_relax()`, a call `backoff()` or `pause()` with no argument), the reset of the expected value, a loop waiting on a `load` of the word with those pauses (test and test-and-set), or nothing. Such a lock has no park, no yield and no bound, so its waiters burn whole quanta while its holder has no core; the library's form is `detail::ParkLock`. Not reported: a compare-exchange that keeps what its failure loaded (a lock-free retry, which fails only when another thread made progress), an exchange of a value that is no constant, and a loop whose body parks, yields or whose condition bounds it. Reported at the loop's keyword (a `do`'s at the `do`). An information code | `sgcl/`, `src/` |
| I12 | RULES 5, Platform headers; DESIGN 306, 1228 | An asm-labelled declaration of a header of `sgcl/` or `src/`, the library's own `extern "C"` name bound to the system's symbol (`int fs_clone(const char* from, const char* to, uint32_t flags) noexcept __asm__("_clonefile");`, an object's `extern const Ref k_class __asm__("_kSecClass");`), that no compatibility test holds: such a declaration has a test that includes the system's header, holds the sizes, offsets and constants against it and compares the symbols' addresses. A test holds a label when it is a file of `tests/` that includes the header by its path and a system header (an angled name ending in `.h` outside the tree; the loader's `<dlfcn.h>`, which declares nothing of the symbol, and the compiler's intrinsics headers are none), that compares an address (calls `dlsym`, or takes `&` of a declaration of the header), and that names both the declaration and the system's symbol: the label without the one underscore of a Mach-O name and without a `$` variant's suffix (`_statfs$INODE64` gives `statfs`; Linux's `lgamma_r` stays as it is), named as code, which compiles only with the system's declaration in scope, or as a string literal, `dlsym`'s. A name in a comment of the test is no name; a symbol quoted in one counts as a string. An inline `asm` statement (`__asm__("" : "+r"(v))`, `asm("yield");`) is no label. Reported at the label's line. A label of another system's build (an `#if` of Linux, of x86-64) carries the mark naming the machine whose test holds it. An information code | `sgcl/`, `src/`; the tests of `tests/` |
| I13 | RULES 5, Platform headers; DESIGN 306, 1228, 1231 | A declaration with C linkage in a header of `sgcl/` whose name does not start with `sgcl_`. A C-linkage name is one entity in every namespace, so a program, a C library it links or a later SDK that declares the same name meets the library's declaration: with another signature the program does not compile, with the same one its call goes to the symbol the library's label binds. The library's name is `sgcl_` and the system's C name, its leading underscores dropped since a C++ identifier holding `__` is reserved, the asm label binding the system's symbol (`int sgcl_tcflush(int fd, int queue) noexcept __asm__("_tcflush");`, `sgcl_dso_handle` for `___dso_handle`). Read: every `extern "C"` with the declaration after it or the block it opens, in every branch of an `#if`, and every asm-labelled declaration outside such a block (I12's reading; an inline `asm` statement is none). A block is one finding at its `extern "C"` line naming every such name in it, a single declaration one at its `extern "C"`, a label outside a block one at the label (on the line of the word the label follows, where a declaration breaks before it). Not reported: a macro of the library's (`SGCL_ABI_SYMBOL`, which spells `sgcl_abi_…`), `extern "C++"`, an `extern` declaration of C++ linkage, a comment, a string, and a header of `src/`, which no program sees. The blocks of Windows, the SDK's own declarations under the SDK's names (MSVC has no asm label), carry the mark. An information code | `sgcl/` |
| L2 | DESIGN 1479, 1482 | A test's dial of the name `localhost` at a port joined at run time: a string literal ending in `localhost:` — alone, or after a scheme and its userinfo, a space, a `/`, an `@`, a `'` or a `=` (`"https://localhost:"`, `"imaps://u:p@localhost:"`, `"CONNECT localhost:"`, curl's `" https://localhost:"`) — that a `+` follows, its closing parentheses aside (`"localhost:" + port`, `string("localhost:") + port`), and the literal `"localhost"` an argument of a member call `.at(…)` or `.url(…)`, through `.` or `->` (a fixture's target or URL by host). A test serves on 127.0.0.1 at a port the system gave it, free there alone; the name leads to `::1` first on macOS, where a listener of another test or program at that port that takes the connection and says nothing wins the dial's race, and the client waits its whole bound. The client dials the listener's address (`tests/net/loopback_target.h`, `target_of`, `url_of`, `loopback_target`) and gives the name by its own option (`tls.server_name`, the http client's `dial`, curl's `--resolve`). Not reported: a name or a host given to a lookup, an option or a parser, a literal with a fixed port (`"localhost:80"`), a comment, and a file of `sgcl/` or `src/`. An information code | `tests/` |
| I14 | RULES 5, Platform headers; DESIGN 1265, 1506 | A platform header in a header of a `detail/` directory of `sgcl/`: an angled name (or a quoted one that resolves to no file of the tree, read as I10 reads it) outside the tree with an extension (`<unistd.h>`, `<sys/stat.h>`, `<pthread.h>`), in every branch of an `#if`, that is no header of ISO C (C17 and C23: `<stdint.h>`, `<string.h>`, `<time.h>`, …) and none of the compiler's own (the intrinsics I10 lists, `<cxxabi.h>`, `<unwind.h>`, `<ptrauth.h>`, `<sanitizer/…>`); the forms I10 reports there (a Windows or framework header, `<termios.h>`, `<sys/ioctl.h>`) stay I10's, and so does a system header in a header outside `detail/`. A header of `sgcl/` includes only headers of `sgcl/`, so every way from `sgcl/` to a platform header ends at an include line one of the two codes reports. The row names how many headers of `sgcl/` outside `detail/` reach it through the include lines of `sgcl/` (an angled `<sgcl/…>`, or a quoted name taken from the including file's directory) and the first of them by path: the headers that bring it into a program. A platform header is seen only by the compiled library: the system's calls go through own `extern "C"` declarations, asm-labelled, or the body moves to a `.cpp` file. Information | `sgcl/` |
| Q1 | RULES 7, Expected values; DESIGN 808, 1591, 1596 | A time cap of a test or a benchmark spelled as perl's alarm sent to the program — `perl -e`, `alarm` and `exec` in the string literals of one line, raw strings included, read together, since the form splits around its seconds (`"perl -e 'alarm " + std::to_string(seconds) + "; exec @ARGV' " + command`), or perl's program `alarm N; exec @ARGV` alone, an argument of a list such as `io::command`'s (`{"-e", "alarm 60; exec @ARGV", "/usr/bin/dns-sd"}`) — or as the shell's `timeout` or `gtimeout` at the start of a command (the start of any literal of the line, after `;`, `|`, `&`, `(` or `exec`) followed by its seconds (options such as `-s KILL` between) and the literal's end or a word that is no unit of time. The alarm goes to the program alone: a program that takes `SIGALRM` and goes on (a Go program, a shell that ignores it) outlives the cap, and the processes the program started hold the test's pipe after the alarm ended it, so the test waits on a hung oracle for as long as it hangs; `timeout` signals the one program too. The cap is `tests/common/capped_run.h` (`sgcl_test::run_capped`, `capped_command`, `capped_perl` with `capped_arguments` for a list), which runs the program in a process group of its own and kills the group with `SIGKILL` at the cap and after the program ends. Not reported: the helper's form, an alarm with no `exec`, a `timeout` followed by a unit (`(timeout 5 s)` in a message) or written as an option (`--timeout 10`), a comment, a file of `sgcl/` or `src/`. An information code | `tests/`, `benchmarks/` |

N2 does not report a detail type that a header of `sgcl/` brings into a public namespace under its own name. This
is the own implementation of a std type, spelled as std spells it (`using detail::md::mdspan;`). The exemption has
these limits:

- **The form.** Only a using-declaration counts, standing at the scope of a namespace that is not a detail one. It
  may stand in any branch of an `#if`; `sgcl/core/mdspan.h` writes its using-declarations in the `#else` of the std
  form.
- **The match.** The type is matched by its qualified name. A using-declaration is looked up from its namespace
  outwards, as the compiler looks it up: `using detail::md::extents;` in `sgcl` names `sgcl::detail::md::extents`.
  A type of the same name in another namespace stays reported.
- **What exempts nothing.** A using-declaration in `src/` brings nothing into the public interface, and neither
  does one in a function's body, in a class or in a detail namespace (`txt::detail` naming core's `ScratchVector`).
- **One set for every run.** Every run uses the same exports, those of the whole of `sgcl/`. A run over some files
  that finds a detail type reads the other headers of `sgcl/` for their exports. So `lint_rules_grep.py sgcl`
  reports in `sgcl/` what the run over the whole tree reports there.

N2 also leaves out an alias that brings a public name in under the same name (`using oid = asn1::oid;`).

S8 leaves out what names a detail type without making a program spell it, each form with its case in the test:

- a public name of a detail type: a public alias or using-declaration of it, at a namespace's scope or in a class
  (`using iterator = detail::Iter;`), which is its public name as an alias of a std type is; a signature that names
  the alias is no finding, since only `detail::` spelled in a parameter or result counts;
- a base, public or not: a public class may derive from a detail class;
- a public object or static member of a detail type (a function object such as `txt::category_of`), and a public
  field of one, a pointer to a function among them (`void (*hook)(detail::Event)`);
- a template's parameter list with its default arguments, a `requires` clause (MIXINS 4 writes a closed list as
  `requires detail::OneOf<T, …>`), a constrained placeholder (`detail::BasicLockable auto&&`), the condition of a
  `noexcept(…)` or an `explicit(…)`, and a concept's definition;
- a friend (`friend struct detail::HandleWord;`), and a private or protected member: the constructor from
  `detail::FromWord` and the two `_handle_word()` are private, so a public one is a finding; a program derives from no
  class of the library but the providers, whose protected members are their copy operations;
- a value: an initializer, a default argument's value, a constructor's member initializers;
- the families line, which a class's page writes out (MIXINS 2);
- a deduction guide, a member defined outside its class (its declaration in the class is read), a specialization
  of a detail template, a forward declaration, and the namespace `std`.

The walk of the classes takes a class defined with a qualified name (`class bzip2::reader final`), its qualifier part
of the class's qualified name; the findings of the codes before DESIGN 1043 over the tree did not change by it.

### The codes of two files

E13 and R2 join two files. Each file gives its facts — an error type's text members and the body of a `message()`, a
handle's state type and a destructor that releases a resource — and the run joins them by the qualified name, looked
up as the compiler looks it up, from the namespace or class where the name is written outwards: `detail::WatchState`
written in `sgcl::demo` names `sgcl::demo::detail::WatchState`, and a state of the same name in another namespace is
another type. A finding stands in the file it names, with that file's marks: E13's at the `message()`'s definition,
in `src/` when it is out of line; R2's, like H2's, at the name of the handle's class.

I14 joins the headers of `sgcl/`: each gives its include lines of `sgcl/` and, in a header of `detail/`, its platform
headers with their lines and marks; the run follows the lines back from a header of `detail/` to every header of
`sgcl/` outside `detail/` that reaches it. A finding stands at the platform header's include line, with that header's
marks.

I12 joins a header with the tests. A header gives its asm labels, each with the name it declares and the system's
symbol; a file of `tests/` gives the headers of the library it includes by their paths, whether it includes a system
header, the words of its code, the identifiers it quotes as strings, the names it takes `&` of and whether it calls
`dlsym`. A finding stands in the header, at the label's line, with the header's marks; a test is never reported.

A run over some files reads the other files of `sgcl/` and `src/` for their facts alone (I14's of `sgcl/`), and those of `tests/` too
where I12 is among its codes, so it reports in the files given what the run over the whole tree reports there, and a
run over a test alone reports nothing of I12. A run over one header with every code takes 2.0 to 2.3 s under a load
average of 27, against 0.9 s before I12 came, which reads `tests/`, and 0.6 s with `--codes I12` alone; the codes of
one file alone take a few milliseconds.

A header `sgcl/demo/watch.h` whose class `watcher` has every part of the protocol but `explicit operator bool` and no
`close()`, while the destructor of its state, `detail::WatchState` in `src/demo/watch.cpp`, calls `::close`, gives
on a run over the header alone (in a tree of its own, `--root`), with status 1 for R2's new finding:

```text
sgcl/demo/watch.h:8: error: lint-rules-grep R2: the handle `sgcl::demo::watcher` has no close() while its state `sgcl::demo::detail::WatchState` releases a system resource in its destructor (close()): a public type holding a system resource releases it explicitly, never at its collection (RULES 3.13)
sgcl/demo/watch.h:8: info: lint-rules-grep H2: the class `sgcl::demo::watcher`, one tracked word `_s`, lacks these parts of the handle protocol: `explicit operator bool` (its default constructor leaves it empty) (RULES 4, Shape of types); a class meant as a value carries the mark with its reason
lint_rules_grep: 1 files in 0.01 s, 1 new, 0 baselined, 0 marked, 1 information, 0 bad marks; per code: R2 1 H2 1
```

A header `src/demo/detail/sys_clock.h` declaring `clock_ticks` and `clock_rate` under the labels `_mach_clock_ticks`
and `_mach_clock_rate`, and its test `tests/demo/sys_clock_platform.cpp`, which includes `<mach/demo_clock.h>` and the
header and compares `&d::clock_ticks` with `&mach_clock_ticks` alone, give on a run over the header in a tree of their
own, with status 0, the information code's one line:

```text
src/demo/detail/sys_clock.h:8: info: lint-rules-grep I12: the declaration `clock_rate`, asm-labelled to the system's `mach_clock_rate`, is held by no compatibility test: a test of tests/ that includes this header and the system's (not <dlfcn.h> alone), names `clock_rate` and `mach_clock_rate` (as code, the SDK's declaration, or as dlsym's string) and compares an address (dlsym, or & of a declaration of the header) (RULES 5, Platform headers; DESIGN 306, 1228); a label of another system's build carries the mark naming the machine that tests it
lint_rules_grep: 1 files in 0.00 s, 0 new, 0 baselined, 0 marked, 1 information, 0 bad marks; per code: I12 1
```

## Running it

```sh
python3 -I tools/lint_rules_grep.py                            # the whole tree
python3 -I tools/lint_rules_grep.py sgcl/net src/net/dns.cpp   # the files given, or the files under a directory
python3 -I tools/lint_rules_grep.py --codes I7,I10             # some codes only
python3 -I tools/lint_rules_grep.py --no-info                  # without the lines of the information codes
python3 -I tools/lint_rules_grep.py --list-codes               # the codes and what each reads
python3 -I tools/lint_rules_grep.py --update-baseline          # freeze today's findings (the whole tree only)
```

`--root TREE` reads another tree, `--baseline FILE` another baseline, `--baselined` prints the frozen findings too,
and `-j N` sets the number of processes (the cores, at most 8, by default). Every new finding is a line
`<file>:<line>: error: lint-rules-grep <code>: <what>`, and a bad mark a line
`<file>:<line>: error: a lint-rules-grep mark …`. A finding of an information code is a line
`<file>:<line>: info: lint-rules-grep H2: <what>`, printed on every run, 197 over the tree today: 166 of H2; six of
P3, at `sgcl/concurrent/detail/skip_list.h:901`, `split_list.h:1916`, `sgcl/core/detail/hash_table.h:1419`,
`rb_tree.h:930`, `sgcl/core/forward_list.h:601` and `sgcl/core/list.h:710`, and none of O1 (O1's eight lines on the
code before DESIGN 1091, the deadlines it fixed); eight of the nine G5, I11 and W6 came with (DESIGN 1149) — G5 at
`sgcl/net/ssh/server.h:388`, SSH's server, whose `max_connections_per_user` counts
a user name; I11 at `sgcl/concurrent/intern.h:299`, `sgcl/core/detail/lent.h:355`,
`src/crypto/x509_revocation_state.h:109`, `src/net/detail/dns_tls.h:196`, `src/net/http/detail/chunks.h:74` and
`src/net/http/detail/doh.h:64`; W6 at `src/async/scheduler.cpp:864`, the lock of a worker's inbox, an exchange with a
`Backoff<16>`; I14 at the 17 platform headers of eight headers of `detail/`: `sgcl/compress/detail/files.h` (3),
`sgcl/core/detail/cpu.h` (1, Linux's `<sys/auxv.h>`, a header of core, on the coordinator's list of core),
`sgcl/crypto/detail/drbg.h` (4), `sgcl/io/detail/beneath.h` (3), `bind.h` (1), `descriptor.h` (1),
`mapped_region.h` (3) and `sgcl/net/detail/fd.h` (1), reached from 4 to 299 headers outside `detail/`; none of I12, whose
four rows over the tree are marked: `objc_msgSend_stret` of x86-64 in `src/io/detail/apple_foundation.h` and Linux's
`statvfs` in `src/io/detail/sys_fs.h`, each held on the machine its mark names, and the two labels of the thread
sanitizer's `__tsan_java_free` in `sgcl/core/detail/os.h`, macOS's and Linux's, which no system header declares and
the link of a TSan build holds; none of I13, whose three rows over the tree are marked: the blocks of
`sgcl/io/detail/win_library.h`, `win_mapping.h` and `win_terminal.h`; none of L2, whose 32 rows over the tree are
marked; none of Q1, whose one row over the tree, `tests/compress/capped_run.cpp`, the old form that test runs, is
marked;
`--no-info` leaves those lines out and keeps their count, and `--list-codes` writes `(information)` after their lines. The last line
counts the files read, the time, the new, frozen and marked findings, the information findings, the bad marks and the
findings per code, marked ones included. Were the line of `sgcl/core/expected.h` that compares two `typeid`s not
frozen, the run over the tree with `--no-info` would give:

```text
sgcl/core/expected.h:261: error: lint-rules-grep E11: type_info compared with ==/!=: a type has one type_info per image in the shared build; use detail::same_type
lint_rules_grep: 14901 files in 2.63 s, 1 new, 277 baselined, 59 marked, 197 information, 0 bad marks; per code: E10 137 E11 2 B3 2 I6 5 I8 6 I10 79 N2 59 X2 1 E13 6 P3 6 H2 166 G5 1 I11 6 W6 1 I12 4 I13 3 L2 32 I14 17 Q1 1
```

A run over the whole tree, about 14,500 files, takes 1.7 to 2.1 s on an Apple M2 Ultra under a load average of 7 to
18, 2.9 s under 21 and 3.5 to 3.8 s under 35, in 8 processes; the codes of DESIGN 1043 took it from 1.7 s to 1.9 s
under a load of 18, with G5, I11 and W6 it took 1.53 to 1.73 s under a load of about 11, and with I12 1.57 and 1.58 s
against 1.59 and 1.52 s without it under a load of 12 (2.3 to 2.5 s under 24), and with I13 2.02 and 1.79 s
against 1.99 and 2.02 s without it under a load of 24, a difference the load does not let show; with L2, which reads
only the files that hold the word, 3.84 s under a load of about 30; with I14 2.13 and 1.89 s against 2.90 and 2.92 s
for a run of every other code under a load of 16, a difference the load does not let show; with `unix` and `linux` read
in `src/`, `tests/` and `benchmarks/` by S6, 3.41 and 3.49 s against 3.08 and 3.37 s without under a load of about 73,
a difference the load does not let show; with Q1, which reads only the files that hold `alarm` or `timeout`, 3.37 and
3.55 s against 3.68 and 3.25 s without it under a load of about 75, a difference the load does not let show.
`sgcl/`, `src/`, `docs/` and the C++ files of `tests/` and `benchmarks/` are read whole; under `--codes I8` alone a
file is read to its first 8 KB. The ctest `lint_rules_grep` runs it over the tree, and `lint_rules_grep_test` is its
own test.

| Exit status | Meaning |
|---|---|
| 0 | No new finding and no bad mark; the findings of the information codes (H2, P3, O1, G5, I11, W6, I12, I13, L2, I14, Q1) do not count |
| 1 | A new finding, or a mark without a reason, or (on a run over the whole tree) a mark with no finding on its line |
| 2 | A tree without `sgcl/`, a path that does not exist or holds no file a code reads, an unknown code, `--update-baseline` with a path or `--codes`, a bad `-j` |

## A finding

A finding of the tree as it was when the codes came is frozen in `tools/lint_rules_grep_baseline.txt`, one line per
finding: the code, the file and the text of its line with its white space collapsed, tab-separated, as the rules
lint's baseline is, so an edit above the line does not move it. A frozen finding is counted and not printed. When a
fix removes one, the run notes `baseline entry of <code> matches nothing any more` without failing, and
`--update-baseline` rewrites the file, which only a run over the whole tree with every code may do. The entries of
the codes before DESIGN 1043 were each read before they were frozen: the defects among them are fixed in their
modules' packages, and their lines go with the fix.

A row may end in a tab and a note, no part of the entry, which `--update-baseline` keeps for the rows still frozen.
The 77 rows of DESIGN 1043 carry `# DESIGN 1043`: I10's system headers in public headers (async 13, compress 1, io
50, net 7, slog 6), the tree's findings when the code came, listed by module for the fix work that follows: each is a
defect its module's package fixes, taking the row out, or a deliberate form that gets its mark. S8, E12, E13 and R2
have no rows: their 118 frozen findings (S8 52, E12 47, E13 15, R2 4) were cleared by DESIGN 1036, each fixed in its
place (a detail type given its public name or moved to a public header, a private tag constructor, `[[nodiscard]]`,
an escaped message, a `close()`) or a mistake of the pattern fixed in the tool, so a finding of those four codes is
always new. Six messages of E13 carry a mark: four whose errors compose the text from literals and numbers alone, the
mark naming where, and two, of `time::error` and `txt::transform_error`, whose sentence is escaped once where it is
stored, in the constructor, the mark naming that place. H2, P3, O1, G5, I11, W6, I12, I13, L2, I14 and Q1, information codes,
have no rows.
The 18 rows of N2 in `sgcl/encoding/dotenv.h` and `sgcl/encoding/ini.h` carry
`the deleted null-key overload of the existing name (DESIGN 998)`: the deleted overloads of a null key that the
`get_…` getters of those two headers gained under the names they already had. The rows of S7, which named the
packages that respelled their files, went with those packages.

A new case that is right as it is — a `virtual` with its strong reason, a deliberate exception — is marked on its
line, or on a comment line directly above it (the comment lines between stay part of the mark's reach):

```text
        virtual void run() = 0;   // lint-rules-grep: ok the job's two calls: a vtable does what a hand-made table would
```

A mark covers every finding on its line, and is read in the source files only: a page that shows one, as this one
does, holds none. A mark without a reason fails every run; a mark whose line has no finding
fails a run over the whole tree, which alone sees every file. A false finding is a defect of the pattern: it is
fixed in the tool, with its case in the test, never frozen.

H2 and R2 report at the name of the class. Their mark stands on any line of the class's head, a `template<…>` line
and the lines of a head split over several included, or on the comment lines directly above the head's first line, and
one mark there covers both. A class whose one `tracked_ptr` is meant as a value (a word that keeps a constant table
alive, the object compared by content) gives that reason for H2, whose line is then no longer printed and is counted
as marked; a handle whose resource is released otherwise gives its reason for R2. E13's mark stands on
the line of the `message()` and names the place where the text was escaped when it was stored, or the places that
compose it from literals alone. G5's mark stands on the line of the field `max_connections`, I11's on the line of the
`static`, W6's on the line of the loop's keyword; each gives the reason the form is right where it stands (a client's
pool rather than a server's, state meant to be one per image, a lock held for a few instructions by one thread).
I12's mark stands on the line of the label or on a comment line above it. It is meant for a label of another system's
build (an `#if` of Linux, of x86-64), which no test of this machine can hold, and names the machine whose test holds
the label against that system's headers, and for a symbol no system header declares (the thread sanitizer runtime's
`__tsan_java_free`), naming what holds it instead (the link of a TSan build); a label of macOS without a test is given
its test, as DESIGN 1228 gave the 45 it found:

```text
        // lint-rules-grep: ok I12: Linux only, held against <sys/statvfs.h> on the Linux machine (untested here)
        int fs_stat_vfs(const char* path, StatVfs* out) noexcept __asm__("statvfs");
```

I13's mark stands on the line of the finding (an `extern "C"`, or a label outside a block) or on a comment line above
it; on a block's `extern "C"` it covers every name of the block. It is meant for a block of the SDK's own
declarations under the SDK's names, one entity with the SDK's header's by design, as the three blocks of Windows are,
where MSVC has no asm label to bind a name of the library's; a declaration of the library's own is renamed to `sgcl_`
and the system's C name instead:

```text
    // lint-rules-grep: ok the SDK's own declarations under its names, one entity with windows.h's (MSVC has no asm label; DESIGN 1231)
    extern "C" {
```

L2's mark stands on the line of the literal or on a comment line above it. It is meant for a place whose point is the
name (the race over the name, a rule that refuses a name, the Host a server sees), which holds its listener on both
loopbacks at the port (`listen_both_loopbacks` of `tests/net/loopback_target.h`, 127.0.0.1 alone on a host without an
IPv6 loopback) or holds `[::1]` at the port bound and not listening, so that no other listener can take it
(`OtherLoopbackHeld`: on macOS a connection there is never answered and the race falls to 127.0.0.1 after its 250 ms
delay; on Linux it is refused), and for a target that reaches no listener of the test (a refusal decided before any
dial, a request that only builds a line), the mark naming which:

```text
    // lint-rules-grep: ok the Host under test is the name; both loopbacks served (DESIGN 1482)
    o.servers = {sgcl::string("https://localhost:" + std::to_string(s.l.local_endpoint().port()) + "/dns-query/kids")};
```

Q1's mark stands on the line of the literal or on a comment line above it. It is meant for a test whose point is the
old form itself, run to show what it leaves:

```text
        return "perl -e 'alarm " + std::to_string(seconds) + "; exec @ARGV' " + command;   // lint-rules-grep: ok the old form this test runs to show what it leaves
```

## What it does not cover

The codes read the text, not the program, and so:

- a macro is not expanded: a name or a call that a macro of the tree writes is not seen, and a macro's own body is
  not read as code;
- the scopes N2 and I6 need are found from the braces of the first branch of every `#if` (the `#elif` and `#else`
  branches are blank for them), so a declaration written only in another branch is not read by those two codes; the
  other codes read every branch, and so do N2's exports, each branch from the scopes of its `#if`;
- N2 does not see a type of detail whose name a macro forms, and a getter is told from a call by the word before its
  name: a `get_` function declared by a macro, or after an unusual return type, may be missed;
- B3 knows a constant by `sizeof` (of any type: `sizeof(int)`, `sizeof(void*)`, `sizeof(const T)`), literals and
  the casts of a length (`static_cast<…>`, `size_t(16)`, `(size_t)16`): a length that is a named constant
  (`BlockSize`, a template parameter) is not reported, and the review keeps that case. A declaration or a definition
  of the function is told from a call by its parameters (a type, with or without a name; `sizeof x` and a subscript
  after one name, `p[i]`, are expressions, an array only after a type and a name or a type, `char to[]`); one whose
  every parameter reads as a product (`T* d, U* s, N* n`) is read as a call, whose length is then no constant. The
  arguments are split at their own commas whatever they hold: `->`, `<<`, `<=` and a `>` closing no `<` are
  operators, and a `<` left open (`a < b`) ends at its parenthesis;
- E11 sees `typeid(…) ==` and `== typeid(…)`; two `type_info` objects compared through pointers or references
  (`*a == *b`) and `std::type_index` are not seen;
- I6 cannot tell a constant whose address is its identity from one whose value alone matters; it reports what can
  change (a variable neither `constexpr` nor const), and a const object compared by address is the review's;
- X2 reads the bound as the literal `64` alone: `alignas(2 * 32)`, `alignas(64u)` and a named constant of 64 are
  not seen;
- S7 reads the spelling alone: the slice of `const char` reached through another alias of the tree, or one whose
  template argument a macro forms, is not seen, and a text that is not a piece of text but bytes stored as `char` is
  the review's to tell, as the respelling of 979 told it by hand;
- S8 reads `detail::` as it is spelled and resolves no name: a public signature that names a detail type through a
  private alias of its class (`using Base = detail::X;`, then `Base::iterator`) or through `decltype(…)` is not seen,
  and a guess would freeze false rows. Whether inline code needs a detail type that a public header defines and no
  public signature names (the settings of a protocol's client, a reader of a format) is no text pattern either, and
  stays the review's;
- E12 knows a verification by its name: one named otherwise (`check`, `validate`, `matches`) is not seen, nor one a
  macro declares, and whether a result of another function may be dropped is the review's;
- E13 cannot see a text escaped where it was stored (the mark names that place), nor a text the error reaches through
  its state (`_s->scenario`) rather than a member of its own;
- H2 cannot decide whether a class with one `tracked_ptr` is a handle or a value (the mark gives the reason), nor
  whether a handle whose state needs an argument has its empty default constructor; it reads the class's own fields,
  not a base's, so a class whose word stands in a base is not seen;
- P3 reads the form of the text, not its type: a temporary built through an alias of `tracked_ptr<void>` or by a
  conversion (`static_cast`) is not seen, nor one dereferenced into the parentheses (`(*p)`), which the declarator
  of a function pointer looks like; a temporary that is meant (a copy kept apart from the object on purpose) carries
  the mark with its reason;
- O1 reads net alone and the sum as it is written: a span copied first into an `int64_t` and added later
  (`int64_t w = d.nanoseconds();`, then `now + w`), a span cast or parenthesized at the sum
  (`now + int64_t(d.nanoseconds())`, `now + (d.nanoseconds())`), a span multiplied or divided before its `+`
  (`2 * d.nanoseconds()`, a doubled wait; `d.nanoseconds() * 2 + now`) and the same sum outside `sgcl/net/` and
  `src/net/` are not seen, and are the review's;
- R2 does not see a resource that a member's own `close()` or destructor releases (a descriptor wrapper) or a function
  of another name that the destructor calls, nor one held by a type that is no one-word handle (an interface value's object, a
  function's local);
- G5 cannot tell a server's fields from a client's pool (both cap `max_connections`), nor see a per-address share
  kept under another name, in another struct or applied without a field; a server whose fields lie under `detail` is
  not read;
- I11 cannot tell whether the header reaches two images at all (a header of `src/` that only the library's units
  include gives one copy), reads the first branch of each `#if` alone, as N2 and I6 do, and reports a static of a
  function the header defines without `inline` as any other, though such a function is a fault of its own;
- W6 reads the loop as written: a loop whose pause is a helper of another name (the body is then more than pauses), a
  `for (;;)` that leaves by a `break`, a loop on a variable an exchange set on another line, and a lock whose word is
  taken in a helper are not seen, while a bound kept by a counter outside the loop's text does not keep a loop from
  being reported;
- I12 sees that a test includes the header and a system header, names a declaration and its symbol and compares an
  address, not that it compares those two: a test that names the right names and holds none of the types, layouts and
  constants, or compares the address of another declaration of the header, holds the label as a full one does. A
  test that reaches the header through another header holds nothing; a label that a macro writes is not seen, nor one
  followed by anything but the end of its declaration (an attribute after the label), and an asm label in a `.cpp`
  file is not read;
- I13 reads names, not types: a mark on a block's `extern "C"` covers every name in the block, so a name added later
  to a marked block is not reported, an asm-labelled one with a short name included, and whether the declarations of
  a marked block are the SDK's type for type is no text pattern (`tests/io/win_declarations_first.cpp` and
  `win_declarations_after.cpp` hold the Windows ones against `windows.h`, on Windows); a type alias or a `typedef` in
  an `extern "C"` (`using handler = void (*)(int);`) is reported as a name, though an alias has no linkage; of a
  declaration with two declarators (`extern "C" int sgcl_first(int), second(int);`) only the first is read; a header
  of `src/` is not read;
- L2 reads a literal and what follows it: a name joined in a helper of another name, a host given apart from its port
  (a host field and a port field, a URL built by parts), a port of a fixed number, a target of `sgcl/` or `src/`, and
  whether a port is a listener's of the same test are not seen; a mark covers the literal's line, so a second dial
  added on it is not reported;
- Q1 reads the literals of one line of a C or C++ file: the form spelled in a shell or Python file of `tests/`, one
  whose pieces stand on several lines (`"perl"` and `"-e"` on one line read with no `alarm` on it; the line with
  `alarm N; exec @ARGV` is reported alone), one a helper of another name builds from pieces or from named constants,
  a `timeout` whose seconds a variable gives (`"timeout " + n`), and a cap of another kind that signals the one
  program (a `kill` of a pid after a sleep) are not seen; a `timeout` followed by a word that is a command and not
  a unit is reported in a message too; whether a program the test starts has a cap at all is no text pattern and
  stays the review's;
- S6 reports the three object-like macros of the Windows headers and the two a compiler predefines only; in a header under `detail/` I10 reports the Windows headers it lists,
  the frameworks spelled `<Name/…>` with a capital and the two headers that leak macros, and I14 every other platform
  header there;
- I14 follows the include lines of `sgcl/` only: a header of `src/` that a header of `sgcl/` includes (refused by the
  isolation check, RULES 11.8), an include whose name a macro spells, a header a header of `std` or of the compiler
  brings in, and a quoted name of the tree that the compiler would find on another directory of its path are not
  followed; a quoted name that resolves to no file of the tree (`"unistd.h"`) is read as the angled one, by I14 in
  `detail/` and I10 outside it; a header of a library outside the tree and the system (none stands in `sgcl/`) is
  reported as a platform header.

Whether a `virtual` has its strong reason, whether a frozen finding is a defect or a deliberate form, and every rule
of sections 3 to 6 that needs the meaning of the code stay the reviewer's.

## Its test

`tests/tools/lint_rules_grep_test.py`, the ctest `lint_rules_grep_test` (label `tools`), writes a scratch tree whose
files hold a positive and a negative form of every code — a field named `interface` and a `network_interface`, a
deleted `bool` overload and the template form, a constant and a computed length, a mixin order and its reverse, an
`inline` variable and a registration trigger, a header with a byte order mark, a data file under its own licence,
a detail type that a public header exports and one that only a detail namespace, a function's body or `src/` names,
a hook as an `inline` variable, a `fork` call and a member `fork`, the slice of `const char` written out in code, in
a comment, in a literal and in a page's table next to `string_slice` and the slices of other types, a `verify`, an
`open` and a `release` without `[[nodiscard]]` beside the forms E12 leaves (`void`, deleted, private, a call, a
constructor's initializer, a qualified definition, `reopen`); the handles of H2, one complete and others each lacking
a part, a class with two words, a nested class in a private and in a public part, a class template, a class defined
with a qualified name, a marked value, and marks on a `template<…>` line and on a split head; every form S8 reports
(a free function's result, a member's parameter, a conversion operator, an operator's parameter, a trailing result, a
deleted constructor, a public constructor from `detail::FromWord` and a public `_handle_word()`, a declaration with a
braced default argument — `= {}`, a nested one, a lambda's body in a default, a body after the list — and the
compound assignment operators) and every form it leaves out (an alias used in signatures, a using-declaration in a
class, a static member, an inline object, a field, a pointer to a function as a field, bases public, private and
protected, template parameter lists with their defaults, a braced default of a public type, a parameter list that
never closes, after which a finding is still reported),
in a public header, in a header under `detail/`, on a page of a class and on a page of `docs/tools/`; the errors of
E13, inline and out of line, escaped, a literal, a member asked only its size, marked, a container member walked by a
range-for whose elements are escaped and one whose elements are not, and a record without `family::error`; the
states of R2 with an out-of-line and an inline destructor, a nested state defined in `src/`, a handle with `close()`
(one declared as slog declares it, exported, `const noexcept`), a state that frees memory alone, states whose
destructor calls a member's `close()` through `.` and through `->` beside one that calls the system's `close(fd)`
unqualified, a state of the same name in another namespace and a marked handle; the temporaries of P3 (in a call, an initializer, a return's branch, two on one statement, a marked one)
beside the forms it leaves (no argument, `nullptr`, `this`, `&x`, two placement `new`s, two function pointers'
types, another namespace's template); the sums of O1 (a member's span on either side, `+=` through an index, a
`std::chrono::nanoseconds` sum, a call's result, in `src/net/` and in a header of `sgcl/net/`, a marked one) beside
the forms it leaves (the helper's call, a `time_point` plus a `duration`, a quotient, a product, a difference, a
comparison, a unary `+`, a copy, a comment and a literal) and the same sum in the helper's file, in `src/core/` and
in `tests/`; the fields structs of G5 (a field set by `=` and one by braces beside a `max_connections_per_user`, a
nested struct whose enclosing one has the share, a marked one, a `static` member that is no constant) beside the
forms it leaves (a struct with the share, a private field, a parameter, a struct under `detail/`, a file of `src/`,
`static constexpr`, `static const` and `const` after the type); the statics of I11 (in an inline function, a
`static constinit thread_local` and a pointer in a static member function, in a block of a template, in a class
template of `sgcl/`, a `const` inside a template's arguments and one after a pointer's `*`) beside the forms it
leaves (`static constexpr`, `static const`, `constexpr static`, `const` after the type, a
`static_assert`, a `static_cast`, a static data member, a function declared `SGCL_VISIBLE`, a marked one, a unit of
`src/`, a header of `tests/`); the loops of W6 (an exchange with `spin_pause()`, one with a `backoff()`, a test and
test-and-set `do … while`, a compare-exchange whose body resets its expected value, an empty body, a `for` with a
pause and no braces, a loop after a block on its line) beside the forms it leaves (a lock-free retry, a bounded loop,
one that yields, one that parks, an exchange of a variable, a marked one, a file of `tests/`); the system headers of I10 in a public header beside the intrinsics and a
standard header; the asm labels of I12 (a declaration its test names without its symbol, one named only in a comment
of the test, the second of two declarations split over lines, the one label of a test that names both and compares
no address, the one label of a test whose only system header is `<dlfcn.h>`) beside the labels held (the symbol named
as code, as `dlsym`'s string, an object's label, a declaration split over lines, a `$INODE64` variant) and the forms
it leaves (a marked Linux label, two inline `asm` statements); the C-linkage names of I13 (a block with a short name
beside an `sgcl_` one, a block whose only short name is a variable, I12's block of labels, a single declaration, a
label outside a block, an unmarked `_WIN32` block) beside the forms it leaves (a block of `sgcl_` names, a single
`sgcl_` declaration and label, a marked `_WIN32` block, so that the mark and not the branch clears it,
`extern "C++"`, an `extern` object of C++ linkage, a comment, a string, an inline `asm` statement,
`SGCL_ABI_SYMBOL`, a header of `src/`); the targets of L2 (a dial of `"localhost:"` and a port, through `string(…)`,
a URL with a scheme and with userinfo, curl's argument after a space, a `CONNECT` line, a name after `=` and after `'`
in spellings the tree does not use (`--url=localhost:`, `'localhost:`), `.url(…, "localhost")`,
`.at("localhost", …)` and `->url(…, "localhost")`) beside the forms it leaves (the listener's address, a server name
option, a helper's argument and a call that is no member's, a fixed port, two literals joined by the compiler, a
lookup, a comparison, the same `=` and `'` forms with a letter before the name or without a `+`, a comment, a marked
line, a file of `src/`); the platform headers of I14 in headers of `detail/` (`<sys/epoll.h>` and `<sys/event.h>`
in the two branches of an `#if`, `<pthread.h>` in a header another header of `detail/` includes, `<pwd.h>` in one
nothing includes, I10's `<sys/socket.h>` beside its frameworks) beside the forms it leaves (ISO C's `<stdint.h>`,
the compiler's `<cxxabi.h>`, `<unwind.h>`, `<sanitizer/asan_interface.h>` and `<arm_neon.h>`, I10's `<termios.h>`, a
header of `std`, an include of `sgcl/`); the caps of Q1 (perl's alarm with its seconds joined at run time and written
in, fed by a pipe, in a raw string, perl's program alone in a list and with its seconds joined, `timeout` before a
`+`, in the third literal of a call, in a subshell, `gtimeout -s KILL` after a `;`, `timeout` after a `|`, a
benchmark's) beside the forms it leaves (the helper's `capped_command`, an alarm with no `exec`, `exec` alone, a
message's `timeout 5 s` and `(timeout 5 s)`, `timeout 30 seconds` after a word, an option `--timeout 10`, a comment,
the form split over two lines, a marked line, a file of `src/`) — each line of a
finding marked with the codes it must give. The forms of the blanking (`'"'`, a raw string on one line and on
several, `"a // b"`, `/*` in a line comment, `'\''`, digit separators, `L'"'`) are each followed by a `virtual` that
must still be reported, so that a tool without its raw-string or character-literal branch fails the run. The run over the tree must give exactly those lines
and codes, and so must a run of each code alone; the lines of H2, P3, O1, G5, I11, W6, I12, I13, L2, I14 and Q1 must be information, with status 0, counted apart, never
written to the baseline and left out by `--no-info`; then the marks (one without a reason, one with nothing to excuse),
the baseline (written, held over two lines inserted above, a new finding failing alone, a fixed one noted, a note at
the end of a row kept), a run over one file of detail that must see the exports of the other headers, a run over two
whose types nothing exports, a run over `sgcl/` that must report what the run over the tree reports there, a run over
the out-of-line `message()` alone and one over the header of handles alone that must read the other side's facts, a
run over the header of I12's labels alone that must read the tests' facts and one over its test alone that must report
nothing, a run over two headers of `detail/` alone that must name the two headers outside `detail/` reaching one of
them through a third and say that none reaches the other (I14; a quoted name of no file of the tree read as the
angled one, by I14 and by I10), `--list-codes` with the twenty-nine codes, and the
calls the tool refuses with status 2; 96 cases in all.
`--tool PATH`
runs another version of the tool on the same tree.

```sh
python3 -I tests/tools/lint_rules_grep_test.py
```

## See also

- [The rules lint](rules_lint.md)
- [The tools](README.md)
