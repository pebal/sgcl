#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The rules of RULES sections 3-6 that a text pattern decides, found in the source without compiling it (DESIGN 900, 1043).

The grep-class codes of the lint inventory of 2026-10-31 (DESIGN 898, package
L2), E12 since DESIGN 1001, and of the escape analysis (DESIGN 1039, 1041,
package 1043), P3 since DESIGN 1019, O1 since DESIGN 1091, G5, I11 and W6 since package 1149, I12 since DESIGN 1228, I13 since DESIGN 1231,
L2 since DESIGN 1482, I14 since package 1506, Q1 since package 1596: twenty-nine rules whose
breach is a form of the text, each decided
by a regular expression over a line, a declaration, a class's body or a file,
with no syntax tree; I12 joins a header's asm labels with the tests that hold them; I14 the include lines of sgcl/; E13 and R2 join what a header of sgcl/ declares with what a
source of src/ defines. Comments, string and character literals are not code and are not read,
but for I8, which reads the comment block a file starts with, I7 and I10,
which read the path of an #include from its line (I7 resolving it as the
compiler does, tools/include_spelling.py), S7, which reads the text
of a file as it is written (a comment and a page's prose name a type as code
does), I12, which reads an asm label's literal and the literals of a test that
name a symbol (a dlsym's, a comment's quoted name too), L2, which reads the
string literals of a test (a target spelled with the name localhost), Q1, which
reads the string literals of a line of a test or a benchmark together (a time cap's command), and the marks.
Every code but H2, P3, O1, G5, I11, W6, I12, I13, L2, I14 and Q1 is a gate code: a finding that is neither frozen in
the baseline nor marked fails the run. H2, P3, O1, G5, I11, W6, I12, I13, L2, I14 and Q1 are information codes (DESIGN 1050: a
new code enters as information and becomes a gate code only after its rows
have been read against the rule's purpose and the owner has seen the count by
kind; a class holding one tracked word may be a value, not a handle; P3
entered with 0 findings over the tree, DESIGN 1025): a finding is printed as
`path:line: info: lint-rules-grep H2: ...`, counted
apart on the summary line, never baselined, never new, and leaves the exit
status alone; a mark still silences it; --no-info leaves the lines out (the
count stays).

  S6   a name `interface`, `near` or `far` in the code of a header under
       sgcl/: the Windows headers define them as object-like macros, so any
       use as a name breaks a program that includes them first (RULES
       section 4, DESIGN 462, 901; min and max follow std and assume
       NOMINMAX, and are not reported); and a name `unix` or `linux` in the
       code of a file of sgcl/, src/, tests/ or benchmarks/: a compiler
       predefines both as object-like macros in a GNU dialect (-std=gnu++20,
       CMake's default) on Linux, so the file does not compile there, the
       library's own sources and tests as a program's (DESIGN 1243, 1252: the
       names that list of predefined macros holds without a leading
       underscore on the supported targets)
  S7   `slice<const char>` written out, in code, a comment or a page: a piece
       of text is spelled `string_slice`, the alias declared beside slice's
       forward declaration in sgcl/core/family.h (RULES section 4, Text in;
       DESIGN 978, 979); the
       alias's own definition line is the one place the type is written out,
       and `slice<const CharT>`, `slice<char>` and `slice<const byte>` are
       other types
  E6   a deleted overload whose one parameter is `bool` (`T(bool) = delete`):
       a string literal converts to bool before a user-defined conversion,
       so the overload captures `T("text")`; the form is
       `template<std::same_as<bool> B> T(B) = delete;` (RULES section 4,
       DESIGN 234); sgcl/, src/ and the programs and signatures of docs/
  E10  `virtual` in sgcl/ or src/: only with a strong reason (RULES section
       4), which the line's mark gives
  E11  `typeid(...)` compared with `==` or `!=` in sgcl/ or src/: a shared
       library gives a type one type_info per image, so the library compares
       types with detail::same_type (RULES section 4); a test or a benchmark
       compares the types of its own image and is not read
  E12  a public function of a header under sgcl/ whose name starts with
       verify, open or release, declared without [[nodiscard]]: a
       verification, an open or a release whose result is dropped is a hole
       (RULES section 4, Errors; DESIGN 1001). Read at the scope of a
       namespace that is no detail one and in a class's public or protected
       part; a function returning void, a deleted overload, a call, a
       definition of a qualified name (x::verify, declared with its
       attribute in its class) and an initializer are not reported
  B3   detail::copy_bytes, fill_bytes or move_bytes whose length is a
       constant (sizeof, a literal, products of them): a fixed width stays
       memcpy/memset, an instruction, not a call (RULES section 5, Bytes);
       sgcl/ and src/ but bytes.h and bytes.cpp. A sizeof of any type
       counts (int, void*, std::size_t, const T, unsigned char), and so do
       the casts of a length (static_cast<...>, size_t(16), (size_t)16); a
       declaration or a definition of the function elsewhere is told from
       a call by its parameters, a type with or without a name (`sizeof x`
       and a subscript after one name are expressions); an argument holding
       -> or >> is split at its own commas (DESIGN 1461)
  I4   SGCL_NO_SANITIZE (or no_sanitize) and a forced inline
       (SGCL_INLINE_HOT, SGCL_ALWAYS_INLINE, always_inline, __forceinline)
       on one declaration in sgcl/ or src/: the inlining cancels the
       caller's exclusion (RULES section 5, DESIGN 452)
  I6   an `inline` variable neither constexpr nor const itself in a header
       under sgcl/ (namespace scope or a static data member): one copy per
       image in the shared build; such state has one definition in the
       library, `extern constinit` in .cpp (RULES section 5). A registration
       trigger (`inline Registration registration{&table};`, whose
       constructor links a node into a registry the library defines once,
       DESIGN 605) is not reported
  I7   an `#include` of a header of the repository that is quoted or
       relative to the including file, in sgcl/, src/, tests/ or benchmarks/:
       every header of the repository is included by its path from the root
       in angle brackets, `<sgcl/core/x.h>`, `<src/io/file_state.h>`,
       `<tests/types.h>` (RULES section 5, DESIGN 1020, 1024). A quoted name
       is resolved as the compiler resolves it (the including file's
       directory first, then the root); one that names no file of the tree (a
       third-party header, a header the build generates) is not read, nor is
       one the rules lint's fixture trees resolve inside themselves
       (tests/tools/rules_lint/fixtures, sim_fixtures: trees of their own); an
       angled name with `.` or `..` parts is a finding. A header under sgcl/
       that includes a file of src/ is a finding in any spelling: only sgcl/
       is installed
  I8   a C, C++ or Objective-C file of sgcl/, src/, tests/ or benchmarks/,
       or a fragment of one the library includes (`.inc`, read for I8
       alone), whose leading comment block lacks the header block: the line
       `// SGCL: a C++20 application platform`, a copyright line and an
       `// SPDX-License-Identifier:` line (RULES section 5, DESIGN 281); data
       under its own licence (an SPDX line other than Apache-2.0) needs no
       copyright line, which NOTICE and licenses/ carry (DESIGN 469)
  I9   two base classes on one line, or `mixin::` bases out of alphabetical
       order, in sgcl/ or src/ (RULES section 5, DESIGN 132)
  I10  a platform SDK or framework header (windows.h and the Windows SDK's,
       <Framework/...> of Apple's) or <termios.h>/<sys/ioctl.h> in a header
       under sgcl/; any other system header (an angled .h name outside the
       tree: <unistd.h>, <sys/inotify.h>) in a header of sgcl/ outside
       detail/, the compiler's own intrinsics headers (<arm_neon.h>,
       <emmintrin.h>, COMPILER_HEADERS) aside, POSIX and libc headers being
       allowed in detail alone; <termios.h>/<sys/ioctl.h> in src/; a call of fork() or
       vfork() in sgcl/ or src/ (a member, a name a class qualifies and a
       declaration are no call); the one exception, pty::start on macOS, is
       frozen or marked where it stands. A quoted name that resolves to no
       file of the tree ("unistd.h", which the compiler then finds on the
       system's path) is read as the angled name, here and in I14 (RULES
       section 5, Platform headers, DESIGN 306, 496, 501, 1506)
  N2   in sgcl/ and src/: a type or alias declared at the scope of a
       `detail` namespace whose name is not PascalCase; in sgcl/: a public
       function named `get_...` (but std's protocol names), a `#define` of a
       macro not spelled SGCL_ in upper case (RULES section 5, Names, DESIGN
       176, 224, 225). A detail type a header of sgcl/ brings into a public
       namespace under its own name (`using detail::md::mdspan;` at the scope
       of a namespace that is not a detail one, in any branch of an #if),
       matched by its qualified name, and an alias of a public name under the
       same name (`using oid = asn1::oid;`) are not reported
  X2   `alignas(64)` on data that is written, or
       hardware_destructive_interference_size, in sgcl/ or src/: fields
       written by different threads are padded with config::cache_line_size
       (128 B on Apple) (RULES section 6, DESIGN 31, 456); alignas(64) of a
       constexpr table or an object that is itself const is no padding and is
       not reported (a const among template arguments, atomic<const T*>, or
       before a *, const char*, does not make the object const); the bound
       is read as the literal 64 alone
  S8   a detail type a program would have to name (RULES 4, Types: "a public
       function takes and returns the public name, never a `detail` type
       directly"; DESIGN 1049), in sgcl/ outside detail/ and outside a
       detail namespace: a public function (free, member, constructor,
       operator, a conversion's type) whose parameter or result (a trailing
       one too) spells `detail::` (a public constructor from a detail tag,
       detail::FromWord, is one: such constructors are private); a public
       type (a class, an enum, an alias) declared in a header under detail/
       at the scope of a namespace of sgcl that is no detail one; in docs/
       (docs/tools aside), a cpp block that is no program (a page's
       signatures) showing such a function (lint_docs' `detail` reads the
       programs). Not findings (a detail type is made public by its public
       name): a public alias or using-declaration of a detail type, in a
       namespace or a class; a base, public or not (a public class may
       derive from a detail class); a public object or static member of a
       detail type (a function object, txt::category_of) and a public field
       of one; a template's parameter list with its default arguments; a
       friend (detail::HandleWord); a private or protected member (the
       FromWord constructor and the two _handle_word() are private); a
       requires clause, a constrained placeholder (detail::Small auto&&), a
       noexcept(...) and an explicit(...) condition (constraints: MIXINS 4
       writes a closed list as requires detail::OneOf<T, ...>); a concept's
       definition; an initializer, a default argument's value and a
       constructor's member initializers (values, no type); the families
       line; a deduction guide; a member defined outside its class (its
       declaration in the class is read); a specialization of a detail
       template; a forward declaration; std's namespace. It cannot see a
       signature that names a detail type through a private alias of its
       class (using Base = detail::X; then Base::iterator in a public
       signature) or through decltype(...): a text pattern does not resolve
       names, and a guess would freeze false rows
  E13  an error type's message() (a class declaring family::error) that
       appends or returns a text member (string, string_view, string_slice,
       a container of them) outside escape_controls/append_escaped_controls
       (src/core/detail/text_checks.cpp), inline in sgcl/ or out of line in
       src/; asking a member's size() or empty() is no append (RULES 4,
       Errors: "text from outside goes into it through
       `detail::escape_controls`, which keeps valid UTF-8 and writes as
       `\\xHH` what a terminal or a log would act on (control characters,
       the controls of bidirectional text, line and paragraph separators)
       and bytes that are not UTF-8"). It cannot see a text
       escaped where it was stored: the mark names that place
  R2   a public handle of sgcl/ (H2's class) that declares no close() while
       its state's destructor releases a system resource (::close, close,
       closedir, munmap, dlclose, CloseHandle, UnmapViewOfFile, FindClose,
       request_stop), the destructor inline or out of line in sgcl/ or src/,
       the state's name looked up as the compiler looks it up (RULES 3.13);
       close is the system call alone (::close(fd), close(fd)): a member's
       close() (x.close(), p->close()) is the member's own (a channel, a
       queue; DESIGN 1036). It does not see a resource released by a
       member's own close() or destructor (a descriptor wrapper), nor one
       held by a type that is no one-word handle (an interface value's
       object, a function's local)
  P3   a temporary `tracked_ptr<void>(x)` or `tracked_ptr<const void>(x)`
       spelled in sgcl/ or src/: a functional cast builds a new word (the
       thread's registration read, the barrier, at the end of the full
       expression the destructor's fence and null store) before the callee
       builds its own from it. A tracked_ptr<T> is passed as the object
       itself: a `const tracked_ptr<const void>&` parameter binds it through
       tracked_ptr's conversion operator (the same word), a kept word is
       built from it by the converting constructor, an assignment takes it as
       it is (RULES 3.5, DESIGN 1019). Not reported: an empty one (`()`), a
       null one (`(nullptr`, `(nullptr, detail::unregistered)`), one made of
       a raw pointer (`(this)`, `(&x)`: no tracked_ptr exists to pass), a
       function pointer type (`tracked_ptr<void> (*)(...)`) and a construction in place
       by a placement new, which builds the word where it lives. An
       information code (DESIGN 1025): its gate is the owner's decision
  O1   in net (sgcl/net/, src/net/), a span of time a program or a peer
       sets added to a point in nanoseconds as a plain integer sum: `x +
       d.nanoseconds()`, `d.nanoseconds() + x`, `x += d.nanoseconds()`, or
       a std::chrono sum `t + std::chrono::nanoseconds(d)`. With d
       duration::max() the sum overflows (undefined; in practice a point in
       the past: a limit meant as none fires at once). The sum goes through
       net::detail::deadline_after (src/net/detail/deadline.h), which
       saturates at the ends of int64_t; a time_point plus an sgcl::duration
       saturates by itself (DESIGN 1091). Not seen: a span copied first into
       an int64_t (`int64_t w = d.nanoseconds(); ... now + w`), a product,
       and code outside net. An information code (DESIGN 1050)
  H2   a public class of sgcl/ outside detail whose only non-static data
       member is one tracked_ptr (however named: _s, _state, _impl, _d) and
       that lacks a part of the handle protocol: `friend struct
       detail::HandleWord`, the two _handle_word() (const and not), the
       constructor from detail::FromWord, `==` (in the class, a defaulted
       <=>, or beside it in the header), and `explicit operator bool` where
       its default constructor leaves it empty (`= default`, an empty body,
       an implicit one, the word without an initializer); one finding per
       class naming the missing parts (RULES 4, Shape of types). A base's
       fields are not read. It cannot decide a class meant as a value: the
       mark on the class's head gives the reason. An information code
       (DESIGN 1050): listed for the cross-module review of DESIGN 1029,
       never failing the run
  G5   a public fields struct of sgcl/ (outside detail/ and a detail
       namespace, its public part) declaring a field `max_connections` whose
       body declares no `max_connections_per_address`: a server's cap of its
       connections without one client's share of it, so one address may take
       every connection (RULES section 5, The group rules: a store any
       client's requests fill has a per-client share of its cap; DESIGN 1040,
       1098, 1102). One body at a time: a nested struct is its own, a share
       given under another name (max_connections_per_user) is none, a
       `static const` or `static constexpr` member a constant, not a field
       (const before or after the type). It cannot
       tell a server's struct from a client's pool, nor see a share kept in
       another struct: the mark gives the reason. Information (package 1149)
  I11  a function-local static in a header of sgcl/ or src/ (every function
       body a header holds is inline, a template's, or static in each unit):
       the library, a test that includes the header and links the shared
       library, and a program each get a copy, so state meant to be one (a
       pool, a hub, a memo) is one per image (DESIGN 1107). Not read: a
       static constexpr or static const (`const` before the type or after
       it, `static int const`), a static member of a class, a
       function marked SGCL_VISIBLE (its images share one definition by
       default visibility, the engine's deliberate form). It reads the first
       branch of each #if alone. Information (package 1149)
  W6   in sgcl/ or src/, a loop (while, do ... while, for) whose condition is
       an exchange of a constant alone (`f.exchange(true)`, negated or
       compared with a constant) or a compare-exchange whose expected value
       the body sets back to a constant (`!w.compare_exchange_weak(e, 1)`
       with `e = 0;`), and whose body only pauses (os::spin_pause, a
       Backoff's call `backoff()`, _mm_pause, __builtin_ia32_pause, __yield),
       sets the expected value back, waits on a load of the word with the
       same pauses (test and test-and-set) or does nothing: a lock with no
       park, no yield and no bound, whose waiters burn whole quanta while
       its holder has no core (DESIGN 1120, 1123: sgcl::detail::ParkLock). A
       compare-exchange that keeps what its failure loaded is a lock-free
       retry, not read. It cannot see a loop spelled for (;;) with a break,
       a pause under another name, a lock whose word is taken in a helper,
       nor a bound or park outside the loop's own text. Information
       (package 1149)
  I12  an asm-labelled declaration of a header of sgcl/ or src/ (the
       library's own extern "C" name bound to a system's symbol, RULES 5,
       Platform headers) that no compatibility test holds: no file of tests/
       that includes the header and a system header (an angled .h name
       outside the tree, not <dlfcn.h> alone) names the declaration and the
       system's symbol (the label without a Mach-O underscore and a $
       variant: as code, which compiles only with the SDK's declaration in
       scope, or as a string, dlsym's), and compares an address (calls dlsym,
       or takes & of a declaration of the header). Reported at the label's
       line; a label of another system's build (#if __linux__, x86-64) carries
       the mark naming the machine that holds it. It cannot see whether the
       test compares what it names (the static_asserts of the types and
       layouts are read by no code), nor a test that reaches the header
       through another include. Information (DESIGN 1228)
  I13  a declaration with C linkage in a header of sgcl/ (after an
       `extern "C"`, alone or in its block, or carrying an asm label; an
       inline asm statement is none) whose name does not start with `sgcl_`
       (nor is a macro SGCL_ of the library's, which spells one): a C-linkage
       name is one entity in every namespace, so a program's, a C library's
       or a later SDK's declaration of it meets the library's, which does not
       compile with another signature and takes the program's call with the
       same one. The library's name is `sgcl_` and the system's C name, its
       leading underscores dropped (a C++ identifier holding `__` is
       reserved), the asm label binding the symbol. A block is one finding at
       its `extern "C"` line naming its names, so a mark there covers it (the
       Windows declarations, the SDK's own under the SDK's names: MSVC has no
       asm label); a name added later to a marked block is not seen. A pointer
       to a function is read by its first name. Information (DESIGN 1231)
  L2   in a C or C++ file of tests/, a dial of the name localhost at a port
       joined at run time: a string literal ending in `localhost:` (alone, or
       after a scheme and userinfo, a space or a quote: "https://localhost:",
       "imaps://u@localhost:", " http://localhost:", "CONNECT localhost:")
       followed by `+`, its closing parentheses aside, or the literal
       "localhost" given to a member call `.at(...)` or `.url(...)` (`->`
       too), a fixture's URL by host. A test serves on 127.0.0.1 at a port
       the system gave it, free there alone; the name leads to ::1 first,
       where another test's or program's listener at that port that takes
       the connection and says nothing wins the dial's race, and the client
       waits its whole bound (DESIGN 1479). The client dials the listener's
       address (tests/net/loopback_target.h) and gives the name by its own
       option (tls.server_name, a dial hook, curl's --resolve); a place
       whose point is the name keeps it, its listener on both loopbacks or
       [::1] at the port held (no other listener there), and carries the
       mark with that reason. It cannot see a
       name joined in a helper of another name, a host given apart from its
       port in another call, nor whether a port is a listener's.
       Information (DESIGN 1482)
  I14  a platform header in a header of a detail/ directory of sgcl/: an
       angled name (or a quoted one that resolves to no file of the tree, as
       in I10) outside the tree with an extension (<unistd.h>,
       <sys/stat.h>, <pthread.h>) that is no header of ISO C (C_STANDARD)
       and none of the compiler's own (COMPILER_HEADERS, <cxxabi.h>,
       <unwind.h>, <ptrauth.h>, <sanitizer/...>), in every branch of an #if;
       the forms I10 reports (an SDK or framework header, <termios.h>,
       <sys/ioctl.h>, a system header outside detail/) are I10's. A header
       of sgcl/ reaches only headers of sgcl/, so every way from sgcl/ to a
       platform header ends at an include line I10 or I14 reports; the row
       names how many headers of sgcl/ outside detail/ reach it by the
       include lines of sgcl/ (an angled <sgcl/...> or a quoted name
       resolved against the including file) and the first of them, the
       headers that bring it into a program. It cannot see a header reached
       through src/ (the isolation check's, RULES 11.8), a name a macro
       spells, nor a header a std or compiler header brings in. Information
       (RULES 5, Platform headers; DESIGN 1265, 1506)
  Q1   in a C or C++ file of tests/ or benchmarks/, a time cap spelled in
       the string literals of one line, raw ones too (read together: the
       form splits around its seconds) as perl's alarm sent to the program,
       `perl -e` with `alarm` and `exec` (`perl -e 'alarm 60; exec @ARGV'
       zip ...`) or perl's program `alarm N; exec @ARGV` alone (an argument
       of io::command's list), or as the shell's timeout(1) or gtimeout(1)
       at the start of a command (any literal's start, after ; | & ( or
       exec) followed by its seconds and the literal's end or a word that is
       no unit of time (`(timeout 5 s)` in a message is none). The alarm goes to the program alone: a program that takes
       SIGALRM and goes on (a Go program, a shell that ignores it) outlives
       the cap, and the processes the program started hold the test's pipe
       after the alarm ended it; timeout(1) signals the one program too
       (RULES section 7, Expected values: every query to an oracle has a
       time cap). The cap is tests/common/capped_run.h, which kills the
       program's process group (DESIGN 1591, 1596). It cannot see a form
       spelled in a shell or Python file, one whose pieces stand on several
       lines, one a helper of another name builds from pieces or named
       constants, nor a timeout whose seconds a variable gives. Information
       (DESIGN 1596)

The baseline, tools/lint_rules_grep_baseline.txt, freezes the findings the
tree had when a code came: one line per finding, the code, the file and the
text of its line with its white space collapsed, tab-separated (as the rules
lint's), so an edit above a line does not move it. A finding the baseline
holds is counted, not printed; an entry that matches nothing any more is
reported as fixed (a note, not a failure) until --update-baseline rewrites
the file. A deliberate case is marked on its line, or on a comment line
directly above it:

    // lint-rules-grep: ok <reason>

A mark covers every finding on its line; a mark with no reason, and (on a
run over the whole tree) a mark whose line has no finding, fail the run. Marks
are read in the source files, never in the pages of docs/.

  tools/lint_rules_grep.py                    the whole tree (sgcl/, src/, tests/, benchmarks/, docs/)
  tools/lint_rules_grep.py PATH ...           the files given, or the files under PATH (relative to the root)
  tools/lint_rules_grep.py --root TREE        another tree
  tools/lint_rules_grep.py --codes E10,X2     only these codes
  tools/lint_rules_grep.py --baselined        print the baselined findings too
  tools/lint_rules_grep.py --no-info          leave out the lines of the information codes (H2, P3, O1, G5, I11, W6, I12, I13, L2, I14, Q1; counted still)
  tools/lint_rules_grep.py --update-baseline  freeze today's findings (the whole tree, every code)
  tools/lint_rules_grep.py --list-codes       the codes and their meanings
  tools/lint_rules_grep.py -j N               N processes (default: the cores, at most 8)

Exit status: 0 clean, 1 a new finding or a bad mark, 2 nothing to read (no
such path, a tree without sgcl/) or a bad call.
"""

import bisect
import collections
import multiprocessing
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True   # no __pycache__ left in tools/
sys.path.insert(0, HERE)
import include_spelling   # noqa: E402  the resolution of an include as the compiler finds it (I7)

BASELINE_NAME = os.path.join("tools", "lint_rules_grep_baseline.txt")
TOP = ("sgcl", "src", "tests", "benchmarks", "docs")
CPP_EXT = (".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp", ".c", ".cc", ".cpp", ".cxx", ".m", ".mm")
# the fragments the library includes inside a definition (src/crypto/detail/ed448_table.inc): read for I8 alone
# (DESIGN 1181), as no other code reads a part of a declaration
I8_ONLY_EXT = (".inc",)
MD_EXT = (".md",)

# The information codes: printed and counted, never baselined, never new, the exit status left alone (DESIGN 1050)
INFO = frozenset(("H2", "P3", "O1", "G5", "I11", "W6", "I12", "I13", "L2", "I14", "Q1"))
# code -> (meaning, the top directories it reads)
CODES = collections.OrderedDict([
    ("S6", ("a name interface, near or far in a public header: an object-like macro of the Windows headers; unix or linux, in sgcl/, src/, tests/ and benchmarks/: an object-like macro a compiler predefines in a GNU dialect on Linux (RULES 4, DESIGN 462, 901, 1252)", ("sgcl", "src", "tests", "benchmarks"))),
    ("S7", ("slice<const char> written out: a piece of text is spelled string_slice (RULES 4, Text in, DESIGN 978, 979)", ("sgcl", "src", "tests", "benchmarks", "docs"))),
    ("E6", ("a deleted overload of one bool parameter: it captures a string literal; write template<std::same_as<bool> B> T(B) = delete (RULES 4, DESIGN 234)", ("sgcl", "src", "docs"))),
    ("E10", ("virtual: only with a strong reason, given by the line's mark (RULES 4)", ("sgcl", "src"))),
    ("E11", ("typeid compared with == or !=: one type_info per image in the shared build; compare with detail::same_type (RULES 4)", ("sgcl", "src"))),
    ("E12", ("a public function named verify*, open* or release* without [[nodiscard]]: a verification, an open or a release whose result is dropped is a hole (RULES 4, Errors)", ("sgcl",))),
    ("B3", ("copy_bytes, fill_bytes or move_bytes of a constant length: a fixed width stays memcpy/memset (RULES 5, Bytes)", ("sgcl", "src"))),
    ("I4", ("SGCL_NO_SANITIZE and a forced inline on one function: the inlining cancels the caller's exclusion (RULES 5, DESIGN 452)", ("sgcl", "src"))),
    ("I6", ("an inline variable that is not constexpr in a public header: one copy per image; one definition in the library, extern constinit in .cpp (RULES 5)", ("sgcl",))),
    ("I7", ("an include of a header of the repository quoted or relative to the including file, or into src/ from a public header: include it by its path from the root in angle brackets (RULES 5, DESIGN 1024)", ("sgcl", "src", "tests", "benchmarks"))),
    ("I8", ("no header block (// SGCL: a C++20 application platform, the copyright line, // SPDX-License-Identifier:) at the top of a source file (RULES 5, DESIGN 281)", ("sgcl", "src", "tests", "benchmarks"))),
    ("I9", ("base classes not one per line, or mixin:: bases out of alphabetical order (RULES 5, DESIGN 132)", ("sgcl", "src"))),
    ("I10", ("a platform SDK or framework header, termios.h or sys/ioctl.h, a system header in a public header outside detail/, or a call of fork or vfork (RULES 5, Platform headers)", ("sgcl", "src"))),
    ("N2", ("a detail type not PascalCase, a public get_ function, a macro not SGCL_ in upper case (RULES 5, Names)", ("sgcl", "src"))),
    ("X2", ("alignas(64) on written data or hardware_destructive_interference_size: pad with config::cache_line_size (RULES 6)", ("sgcl", "src"))),
    ("S8", ("a detail type a program would have to name: a public function of sgcl/ whose parameter or result spells detail::, a public type declared under detail/, a page's signature showing such a function (RULES 4, Types; DESIGN 1049)", ("sgcl", "docs"))),
    ("E13", ("an error type's message() writing a text member without escape_controls: text from outside goes into it through detail::escape_controls, which keeps valid UTF-8 and writes as \\xHH what a terminal or a log would act on (control characters, the controls of bidirectional text, line and paragraph separators) and bytes that are not UTF-8 (RULES 4, Errors)", ("sgcl", "src"))),
    ("R2", ("a public handle without close() whose state releases a system resource in its destructor (RULES 3.13)", ("sgcl", "src"))),
    ("P3", ("a temporary tracked_ptr<void>(x) or tracked_ptr<const void>(x) spelled at a use: pass the object itself, which a const tracked_ptr<const void>& binds through the conversion operator (RULES 3.5, DESIGN 1019)", ("sgcl", "src"))),
    ("O1", ("in net, a span added to a point in nanoseconds as a plain sum (x + d.nanoseconds(), t + std::chrono::nanoseconds(d)): it overflows at duration::max(); add through net::detail::deadline_after, which saturates (RULES 5, Checks; DESIGN 1091)", ("sgcl", "src"))),
    ("H2", ("a public class whose state is one tracked word outside the handle protocol: the HandleWord friend, the two _handle_word(), the FromWord constructor, ==, explicit operator bool beside an empty default constructor (RULES 4, Shape of types)", ("sgcl",))),
    ("G5", ("a public fields struct with max_connections and no max_connections_per_address beside it: no client's share of the cap (RULES 5, The group rules; DESIGN 1040, 1098, 1102)", ("sgcl",))),
    ("I11", ("a function-local static in a header of sgcl/ or src/: one copy per image that compiles the function (DESIGN 1107)", ("sgcl", "src"))),
    ("W6", ("a lock taken by an exchange or a compare-exchange in a loop that only pauses: no park, no yield, no bound (DESIGN 1120, 1123)", ("sgcl", "src"))),
    ("I12", ("an asm-labelled declaration of a header of sgcl/ or src/ that no compatibility test holds: no test including the header and a system header names it and the system's symbol and compares an address (RULES 5, Platform headers; DESIGN 306, 1228)", ("sgcl", "src", "tests"))),
    ("I13", ("a declaration with C linkage in a header of sgcl/ (in an extern \"C\" block, or asm-labelled) whose name does not start with sgcl_: one entity with every C declaration of that name a program, a C library or a later SDK makes (RULES 5, Platform headers; DESIGN 306, 1228, 1231)", ("sgcl",))),
    ("L2", ("a test's dial of the name localhost at a port joined at run time (\"localhost:\" + port, .url(..., \"localhost\")): ::1 comes first, where another listener at that port wins the race; dial the listener's address, the name by the client's option (DESIGN 1479, 1482)", ("tests",))),
    ("I14", ("a platform header (POSIX, libc beyond ISO C) in a header of a detail/ directory of sgcl/, the public headers of sgcl/ that reach it named: no header under sgcl/ includes a platform header by any path (RULES 5, Platform headers; DESIGN 1265)", ("sgcl",))),
    ("Q1", ("a time cap spelled as perl's alarm sent to the program (perl -e 'alarm N; exec @ARGV') or the shell's timeout: a program that takes SIGALRM (a Go program) and the processes a program started outlive it; run it through tests/common/capped_run.h, which kills the program's group (RULES 7, Expected values; DESIGN 1591, 1596)", ("tests", "benchmarks"))),
])

MARK = "lint-rules-grep: ok"
MARK_RE = re.compile(r"//\s*lint-rules-grep:\s*ok\b(.*)$")

# ---------------------------------------------------------------- reading the text

# One pass over the text: comments, string and character literals (raw ones too) become spaces, newlines kept, so
# every offset and line stays where it was. Every branch starts with a literal character, which lets the regular
# expression engine skip to the next / " ' or R at C speed; a prefix (u8, u, U, L) stays in the code as a word. A
# character literal is at most 8 characters long and closed on its line; a ' right after a word character is a digit
# separator (1'000, 0xFF'FF), unless the word is a literal's prefix (u8'x', L'x'), and opens none: 1'0, c = '"' must not
# read '0, c = ' as a literal and the " after it as a string to the end of the line.
TOKENS = re.compile(r"""//[^\n]*|/\*.*?(?:\*/|\Z)|R"([^()\\\s"]{0,16})\(.*?(?:\)\1"|\Z)|"(?:\\.|[^"\\\n])*"?|'(?:(?<!\w')|(?<=\bu8')|(?<=\b[uUL]'))(?:\\.|[^'\\\n]){1,8}'""", re.S)
NOT_NEWLINE = re.compile(r"[^\n]")


def _blank_match(m):
    s = m.group(0)
    if "\n" not in s:
        return " " * len(s)
    return NOT_NEWLINE.sub(" ", s)


def blank(text):
    """The text with its comments and literals as spaces (newlines kept)."""
    return TOKENS.sub(_blank_match, text)


DIRECTIVE_LINE = re.compile(r"^[ \t]*#[ \t]*(\w*)(?:[^\n]*\\\n)*[^\n]*", re.M)


def without_directives(code, first_branch):
    """The code with every preprocessor line (and its continuations) as spaces; with first_branch, also the lines of
    every #elif and #else branch, so the braces of the code read balance as one branch's do."""
    if "#" not in code:
        return code
    parts = []
    stack = []
    active = True
    last = 0
    for m in DIRECTIVE_LINE.finditer(code):
        piece = code[last:m.start()]
        parts.append(piece if active else NOT_NEWLINE.sub(" ", piece))
        parts.append(NOT_NEWLINE.sub(" ", m.group(0)))
        last = m.end()
        if first_branch:
            d = m.group(1)
            if d in ("if", "ifdef", "ifndef"):
                stack.append(active)
            elif d in ("elif", "else", "elifdef", "elifndef"):
                if stack:
                    active = False
            elif d == "endif":
                if stack:
                    active = stack.pop()
    piece = code[last:]
    parts.append(piece if active else NOT_NEWLINE.sub(" ", piece))
    return "".join(parts)


class Source:
    """One file: its text, the text without comments and literals, and the line of an offset."""

    def __init__(self, rel, text):
        self.rel = rel
        self.text = text
        self._code = None
        self._plain = None
        self._branch = None
        self._starts = None
        self._lines = None
        self._walk = None
        self._classes = None
        self.heads = {}   # the line of a class's name: the first line of its head (a mark there covers H2 and R2)

    @property
    def code(self):
        if self._code is None:
            self._code = blank(self.text)
        return self._code

    @property
    def plain(self):
        """The code without preprocessor lines (every branch)."""
        if self._plain is None:
            self._plain = without_directives(self.code, False)
        return self._plain

    @property
    def branch(self):
        """The code of the first branch of every #if, without preprocessor lines: its braces balance."""
        if self._branch is None:
            self._branch = without_directives(self.code, True)
        return self._branch

    def line_of(self, pos):
        if self._starts is None:
            self._starts = [0] + [m.end() for m in re.finditer("\n", self.text)]
        return bisect.bisect_right(self._starts, pos)

    def line_text(self, n):
        if self._lines is None:
            self._lines = self.text.split("\n")
        return self._lines[n - 1] if 0 < n <= len(self._lines) else ""


# A balanced pair of parentheses, three levels deep.
BAL = r"\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)"


def closing(code, open_pos, pairs="()"):
    """The offset of the bracket closing the one at open_pos, or -1."""
    depth = 0
    o, c = pairs
    for i in range(open_pos, min(len(code), open_pos + 20000)):
        ch = code[i]
        if ch == o:
            depth += 1
        elif ch == c:
            depth -= 1
            if depth == 0:
                return i
    return -1


def split_top(s):
    """s split at its commas outside (), [], {} and <> (a < counts as a bracket here: template arguments). `->`,
    `<<`, `<=` and a `>` that closes no `<` are operators, never brackets (DESIGN 1461: `p->x` in an argument made
    the depth negative and left the later commas unsplit); a closing ), ] or } closes the `<`s left open inside it
    (a comparison `a < b`)."""
    out, stack, last, i, n = [], [], 0, 0, len(s)
    while i < n:
        ch = s[i]
        nxt = s[i + 1] if i + 1 < n else ""
        if (ch == "-" and nxt == ">") or (ch == "<" and nxt in "<="):
            i += 2
            continue
        if ch in "([{<":
            stack.append(ch)
        elif ch == ">":
            if stack and stack[-1] == "<":
                stack.pop()
        elif ch in ")]}":
            want = "([{"[")]}".index(ch)]
            while stack and stack[-1] == "<":
                stack.pop()
            if stack and stack[-1] == want:
                stack.pop()
        elif ch == "," and not stack:
            out.append((last, s[last:i]))
            last = i + 1
        i += 1
    out.append((last, s[last:]))
    return out


# ---------------------------------------------------------------- scopes

NAMESPACE_HEAD = re.compile(r"(?:^|[\s;{}])(inline\s+)?namespace\b([\w:\s]*)$")
CLASS_KEY = re.compile(r"\b(class|struct|union)\s+((?:\[\[[^\]]*\]\]\s*|alignas\s*" + BAL + r"\s*|SGCL_\w+\s*(?:" + BAL + r")?\s*)*)((?:\w+\s*::\s*)*)(\w+)")
CLASS_REST = re.compile(r"\s*(<.*>)?\s*(final\s*)?(:(?!:).*)?\s*$", re.S)
ENUM_HEAD = re.compile(r"\benum\s+(?:class\s+|struct\s+)?(?:\[\[[^\]]*\]\]\s*)?(\w+)\s*(?::[^{;]*)?$")
ACCESS = re.compile(r"\b(public|private|protected)\s*:(?!:)")


class Scope:
    __slots__ = ("kind", "names", "detail", "access", "name", "path", "qual")

    def __init__(self, kind, names=(), detail=False, access="public", name="", path=(), qual=None):
        self.kind = kind          # "ns", "class" or "other" (a function's body, an initializer, an enum)
        self.names = names
        self.detail = detail      # a namespace named detail is this scope or encloses it
        self.access = access
        self.name = name
        self.path = path          # the names of the enclosing namespaces, inline ones (v1) left out: ("sgcl", "detail")
        self.qual = path if qual is None else qual   # path and the enclosing classes' names: ("sgcl", "io", "file")


def namespace_names(head):
    """(every name, the names that are not inline namespaces) of the head of a namespace definition."""
    names, path = [], []
    inline_all = bool(head.group(1))
    for piece in head.group(2).split("::"):
        words = piece.split()
        if not words:
            continue
        name = words[-1]
        names.append(name)
        if not (inline_all or "inline" in words[:-1]):
            path.append(name)
    return tuple(names), tuple(path)


def class_head(seg):
    """(name, specialization, the offset of the name, its qualifier) of the class a segment ending in { or ; heads,
    else None: `class bzip2::reader final : ...` is reader qualified by (bzip2,)."""
    last = None
    for m in CLASS_KEY.finditer(seg):
        last = m
    if not last:
        return None
    before = seg[:last.start()]
    if re.search(r"\benum\s*$", before):
        return None
    rest = seg[last.end():]
    if "(" in rest and not rest.lstrip().startswith(":"):
        return None
    r = CLASS_REST.match(rest)
    if not r:
        return None
    return last.group(4), bool(r.group(1)), last.start(4), tuple(w.strip() for w in last.group(3).split("::") if w.strip())


def walk(src):
    """The segments of the file (cached: N2 and I6 read the same walk)."""
    if src._walk is None:
        src._walk = list(_walk(src))
    return src._walk


def walk_every_branch(src):
    """The segments of every branch of every #if, each branch read from the scopes its #if stands in, the scopes after
    the #endif those of the first branch (not cached: the exports of N2 alone read it)."""
    return _walk(src, True)


def _walk(src, every_branch=False):
    """Every declaration segment of the first branch of the file (with every_branch, of every branch): (segment, its
    offset, the char that ends it, the scope it stands in). A segment is the text since the last ;, { or }."""
    code = src.plain if every_branch else src.branch
    directives = collections.deque((m.start(), m.end(), m.group(1)) for m in DIRECTIVE_LINE.finditer(src.code)) if every_branch and "#" in src.code else ()
    frames = []   # per open #if: [the scopes at the #if, the scopes at the end of its first branch]
    stack = [Scope("ns")]
    last = 0
    for m in re.finditer(r"[{};]", code):
        pos = m.start()
        ch = code[pos]
        while directives and directives[0][0] < pos:
            _, end, d = directives.popleft()
            if d in ("if", "ifdef", "ifndef"):
                frames.append([list(stack), None])
            elif d in ("elif", "else", "elifdef", "elifndef") and frames:
                if frames[-1][1] is None:
                    frames[-1][1] = list(stack)
                stack = list(frames[-1][0])
                last = max(last, end)
            elif d == "endif" and frames:
                f = frames.pop()
                if f[1] is not None:
                    stack = f[1]
                    last = max(last, end)
        seg = code[last:pos]
        top = stack[-1]
        if top.kind == "class":
            for a in ACCESS.finditer(seg):
                top.access = a.group(1)
        hidden = any(x.kind == "class" and x.access == "private" for x in stack[:-1])
        yield seg, last, ch, top, (top.access, hidden)
        if ch == "{":
            ns = NAMESPACE_HEAD.search(seg)
            if ns:
                names, path = namespace_names(ns)
                stack.append(Scope("ns", names, top.detail or "detail" in names, path=top.path + path, qual=top.qual + path))
            else:
                head = class_head(seg) if top.kind != "other" else None
                if head:
                    kw = re.findall(r"\b(class|struct|union)\b", seg)
                    stack.append(Scope("class", (), top.detail or "detail" in head[3], "private" if kw and kw[-1] == "class" else "public",
                                       head[0], top.path, top.qual + head[3] + (head[0],)))
                else:
                    stack.append(Scope("other", (), top.detail, path=top.path, qual=top.qual))
        elif ch == "}":
            if len(stack) > 1:
                stack.pop()
        last = pos + 1


# ---------------------------------------------------------------- the codes

def add(out, src, code, pos, what, key=None):
    """A finding; key, N2's alone, is the qualified name of a detail type (sgcl::detail::md::extents)."""
    out.append((code, src.line_of(pos), what, key))


S6_NAMES = re.compile(r"(?<![\w])(interface|near|far|unix|linux)\b")
S6_PREDEFINED_NAMES = re.compile(r"(?<![\w])(unix|linux)\b")
# the names a compiler predefines as object-like macros in a GNU dialect (-std=gnu++20) on Linux: the whole list of
# predefined macros without a leading underscore on the supported targets and dialects (DESIGN 1252); the Apple
# targets' TARGET_OS_* and mingw's WIN32, WIN64, WINNT are upper case, which no public name of the library is
S6_PREDEFINED = frozenset(("unix", "linux"))


def check_s6(src, out):
    # the Windows headers' three are a matter of public headers; the two predefined names break every file of the tree
    public = src.rel.startswith("sgcl/")
    if not re.search(r"\b(?:interface|near|far|unix|linux)\b" if public else r"\b(?:unix|linux)\b", src.text):
        return
    for m in (S6_NAMES if public else S6_PREDEFINED_NAMES).finditer(src.plain):
        if m.group(1) in S6_PREDEFINED:
            add(out, src, "S6", m.start(), "the name `%s` is an object-like macro a compiler predefines in a GNU dialect (-std=gnu++20) on Linux: rename it, as time::datetime::unix_seconds was (DESIGN 1252)" % m.group(1))
        else:
            add(out, src, "S6", m.start(), "the name `%s` is an object-like macro of the Windows headers: rename it, as net::network_interface was (DESIGN 462)" % m.group(1))


# slice<const char> as written, spaced or escaped the way a page escapes a template (slice\\<const char\\>); the
# alias's own definition line is the one place the type stands out, and slice<const CharT>, slice<char> and
# slice<const byte> are other types. The text is read as it is written: a comment and a page's prose name a type
# as code does
S7_RE = re.compile(r"(?<![\w])slice\s*\\?<\s*const\s+char\s*\\?>")
S7_ALIAS = re.compile(r"^\s*using\s+string_slice\s*=\s*slice<const char>\s*;")


def check_s7(src, out):
    if "slice" not in src.text:
        return
    for m in S7_RE.finditer(src.text):
        if S7_ALIAS.match(src.line_text(src.line_of(m.start()))):
            continue
        add(out, src, "S7", m.start(), "`slice<const char>` written out: a piece of text is spelled `string_slice`, the alias of sgcl/core/family.h (RULES 4, Text in; DESIGN 978)")


E6_RE = re.compile(r"\(\s*(?:const\s+)?bool\s*(?:&{1,2})?\s*\w*\s*\)\s*(?:const\s*)?(?:&{1,2}\s*)?(?:noexcept\s*(?:" + BAL + r")?\s*)?=\s*delete\b")


def check_e6(src, out):
    if "bool" not in src.text or "delete" not in src.text:
        return
    for m in E6_RE.finditer(src.code):
        add(out, src, "E6", m.start(), "a deleted overload of one bool parameter captures `f(\"text\")`: write `template<std::same_as<bool> B> f(B) = delete;`")


FENCE = re.compile(r"^```(\w*)[^\n]*\n(.*?)^```", re.S | re.M)


def check_e6_page(src, out):
    if "bool" not in src.text or "delete" not in src.text:
        return
    for f in FENCE.finditer(src.text):
        if f.group(1) not in ("cpp", "c++", "cxx"):
            continue
        body = blank(f.group(2))
        for m in E6_RE.finditer(body):
            add(out, src, "E6", f.start(2) + m.start(), "a signature of a deleted bool overload: the header's form is `template<std::same_as<bool> B> T(B) = delete;`")


def check_e10(src, out):
    if "virtual" not in src.text:
        return
    for m in re.finditer(r"\bvirtual\b", src.plain):
        add(out, src, "E10", m.start(), "virtual: only with a strong reason, written as the line's mark `// lint-rules-grep: ok <reason>` (RULES 4)")


E11_RE = re.compile(r"(?:==|!=)\s*typeid\s*\(|\btypeid\s*" + BAL + r"\s*(?:==|!=)")


def check_e11(src, out):
    if "typeid" not in src.text:
        return
    for m in E11_RE.finditer(src.code):
        add(out, src, "E11", m.start(), "type_info compared with ==/!=: a type has one type_info per image in the shared build; use detail::same_type")


BYTES_CALL = re.compile(r"(copy|fill|move)_bytes\s*\(")
SIZEOF = re.compile(r"\bsizeof\s*(?:\.\.\.\s*)?" + BAL + r"|\bsizeof\s+[\w.:>\-\[\]]+")
CONSTANT = re.compile(r"[\s(){}*+\-<>]*(?:(?:0[xX][0-9a-fA-F]+|\d+)[uUlLzZ]*[\s(){}*+\-<>]*)+")
B3_FILES = ("sgcl/core/detail/bytes.h", "src/core/detail/bytes.cpp")
# A parameter of a declaration: names (qualified, with template arguments), *, &, a pack's ... and an array's [],
# never a call, a literal or an operator but * and &; a default after a top-level = is cut off first.
B3_PARAM = re.compile(r"\s*(?:(?:::\s*)?[A-Za-z_]\w*(?:\s*::\s*[A-Za-z_]\w*)*(?:\s*<[^()]*>)?\s*[*&]*\s*)+(?:\.\.\.\s*\w*\s*)?(?:\[[^\]]*\]\s*)*")
B3_NAME = re.compile(r"(?:::\s*)?[A-Za-z_]\w*(?:\s*::\s*[A-Za-z_]\w*)*(?:\s*<[^()]*>)?")
# Words an expression never holds outside a sizeof, a cast or a template argument (those are taken out first).
B3_TYPE_WORDS = frozenset(("void", "bool", "char", "char8_t", "char16_t", "char32_t", "wchar_t", "short", "int", "long",
                           "signed", "unsigned", "float", "double", "const", "volatile", "auto", "size_t", "ptrdiff_t"))
B3_DEFAULT = re.compile(r"(?<![=!<>])=(?!=)")
# The operators spelled as words, whose operand would read as a type and its name (`sizeof x`, `alignof T`)
B3_OPERATORS = re.compile(r"\b(?:sizeof|alignof)\s*(?:\.\.\.\s*)?" + BAL + r"|\b(?:sizeof|alignof)\s+[\w.:>\-\[\]]+")
# The casts of a length, taken out before it is read as a constant: static_cast<...>, a functional cast to an
# integer type (size_t(16), std::uint32_t(4)), a C cast to a built-in or a std integer type ((size_t)16).
B3_INT_TYPE = r"(?:std\s*::\s*)?(?:size_t|ptrdiff_t|u?int(?:8|16|32|64|ptr|max)_t)"
B3_CASTS = re.compile(r"\bstatic_cast\s*<[^<>()]*(?:<[^<>()]*>[^<>()]*)*>"
                      r"|(?<![\w:])" + B3_INT_TYPE + r"\s*(?=[({])"
                      r"|\(\s*(?:(?:const|volatile|signed|unsigned|short|long|int|char|bool)\b\s*)+\)"
                      r"|\(\s*" + B3_INT_TYPE + r"\s*\)")


def b3_parameter(arg):
    """True when arg can only be a parameter of a declaration: a type with or without a name (`size_t n`,
    `const void* s`, `void*`, `unsigned char`, `T&`), never an expression. `a * b` alone is either, and decides
    nothing: a declaration whose every parameter reads so (`T* d, U* s, N* n`) is read as a call, its length no
    constant."""
    m = B3_DEFAULT.search(arg)
    if m:
        arg = arg[:m.start()]
    arg = B3_OPERATORS.sub(" 1 ", arg).strip()   # `sizeof x` is no type and a name (DESIGN 1461, fix round 1)
    if not arg or not B3_PARAM.fullmatch(arg):
        return False
    if arg.endswith("]"):
        # an array after a type and its name, or a type alone (`T a[]`, `char[]`); after one name a subscript
        return b3_parameter(re.sub(r"(?:\s*\[[^\]]*\])+$", "", arg))
    if arg[-1] in "*&" or arg.endswith("..."):
        return True   # a type without a name, a pack: no expression ends so
    names = list(B3_NAME.finditer(arg))
    if any(n.group(0).split("::")[-1].strip() in B3_TYPE_WORDS for n in names):
        return True   # a keyword or a std width at the top level of an expression is no expression
    return any(not arg[a.end():b.start()].strip() for a, b in zip(names, names[1:]))   # a type and its name


def check_b3(src, out):
    if src.rel in B3_FILES or "_bytes" not in src.text:
        return
    code = src.plain
    for m in BYTES_CALL.finditer(code):
        if m.start() and (code[m.start() - 1].isalnum() or code[m.start() - 1] in "_.>"):
            continue   # another name (memcopy_bytes) or a member (x.copy_bytes)
        open_pos = m.end() - 1
        end = closing(code, open_pos)
        if end < 0:
            continue
        args = split_top(code[open_pos + 1:end])
        if len(args) != 3:
            continue
        length = args[-1][1]
        if not length.strip() or any(b3_parameter(a) for _, a in args):
            continue   # a declaration or a definition of the function, not a call: its parameters are types
        s = SIZEOF.sub(" 1 ", length)
        s = B3_CASTS.sub(" ", s)
        if CONSTANT.fullmatch(s):
            add(out, src, "B3", m.start(), "%s_bytes of a constant length `%s`: a fixed width stays std::memcpy/memset, an instruction (RULES 5, Bytes)" % (m.group(1), " ".join(length.split())))


NO_SANITIZE = re.compile(r"\bSGCL_NO_SANITIZE\b|\bno_sanitize\w*\b")
FORCE_INLINE = re.compile(r"\bSGCL_INLINE_HOT\b|\bSGCL_ALWAYS_INLINE\b|\balways_inline\b|\b__forceinline\b")


def check_i4(src, out):
    if "SGCL_NO_SANITIZE" not in src.text and "no_sanitize" not in src.text:
        return
    code = src.plain
    last = 0
    for m in re.finditer(r"[{};]", code):
        seg = code[last:m.start()]
        n = NO_SANITIZE.search(seg)
        if n and FORCE_INLINE.search(seg):
            add(out, src, "I4", last + n.start(), "SGCL_NO_SANITIZE and a forced inline on one function: inlining cancels the caller's exclusion (DESIGN 452)")
        last = m.end()


ATTRS = re.compile(r"__attribute__\s*\(\(.*?\)\)|alignas\s*" + BAL + r"|\[\[.*?\]\]|decltype\s*" + BAL, re.S)
TEMPLATE_PREFIX = re.compile(r"^\s*template\s*<", re.S)


def strip_template_prefix(seg):
    m = TEMPLATE_PREFIX.match(seg)
    if not m:
        return seg
    depth = 0
    for i in range(m.end() - 1, len(seg)):
        if seg[i] == "<":
            depth += 1
        elif seg[i] == ">":
            depth -= 1
            if depth == 0:
                return strip_template_prefix(seg[i + 1:])
    return seg


TEMPLATE_ARGS = re.compile(r"<[^<>;{}]*>")
# The declarator of a pointer or a reference to a function or an array, (*hook)(int), (&f)() or (&table)[4], with the
# parameters or bounds and the qualifiers after it
POINTER_DECLARATOR = re.compile(r"\(\s*(?:\w+\s*::\s*)*[*&]+\s*(?:const\s+|volatile\s+)*(\w+)\s*(?:\[[^\]]*\]\s*)?\)\s*(?:" + BAL + r"|(?:\[[^\]]*\]\s*)+)[\s\w&]*$")


def without_template_args(head):
    """head with every list of template arguments (innermost first) as a space: std::atomic<void (*)(int)> x reads
    std::atomic x. An operator's name is left as it is."""
    if "operator" in head:
        return head
    while True:
        h = TEMPLATE_ARGS.sub(" ", head)
        if h == head:
            return h
        head = h


def is_variable(decl):
    """Whether a declaration (without its template prefix) declares a variable: no ( before its initializer once the
    template arguments are dropped, or a declarator of a pointer or reference to a function (void (*hook)(int))."""
    d = ATTRS.sub(" ", decl)
    head = d.split("=", 1)[0]
    if "operator" in head:
        return False
    head = without_template_args(head)
    p = POINTER_DECLARATOR.search(head)
    if p:
        head = head[:p.start()] + " " + p.group(1)
    return "(" not in head and re.search(r"\w\s*(?:\[[^\]]*\]\s*)?$", head.rstrip())


# A registration trigger: an object whose constructor links a node of its own into a registry the library defines once
# (the tables of an optional header, DESIGN 494, 605); a copy per image registers the same table again, which the
# registry's lookup takes as the first. It is no state of its own.
REGISTRATION = re.compile(r"\b\w*Registration\s+\w+\s*(?:\{|$)")


def is_const_object(decl):
    """Whether the variable itself is const (const T x, T const x, T* const x, void (*const f)()): its copies cannot
    differ by value. A const among template arguments (std::atomic<const T*>) is the argument's, not the object's."""
    head = ATTRS.sub(" ", decl).split("=", 1)[0]
    head = without_template_args(re.sub(r"\{.*$", "", head, flags=re.S))
    p = POINTER_DECLARATOR.search(head)
    if p:
        head = head[:p.start()] + head[p.start() + 1:p.end()].split(")", 1)[0]   # void (*const hook)(int): void *const hook
    if "*" in head or "&" in head:
        return bool(re.search(r"[*&]\s*const\b[^*&]*$", head))
    return bool(re.search(r"\bconst\b", head))


def check_i6(src, out):
    if "inline" not in src.text:
        return
    for seg, start, ch, top, _ in walk(src):
        if ch == "}" or top.kind == "other" or "inline" not in seg:
            continue
        m = re.search(r"\binline\b(?!\s+namespace)", seg)
        if not m or re.search(r"\b(?:constexpr|consteval|namespace|using|typedef|friend|concept)\b", seg):
            continue
        decl = strip_template_prefix(seg)
        if not is_variable(decl) or is_const_object(decl) or REGISTRATION.search(decl.split("=", 1)[0]):
            continue
        add(out, src, "I6", start + m.start(), "an inline variable that is not constexpr: one copy per image in the shared build; define it once in the library (extern constinit in .cpp, SGCL_API)")


INCLUDE = re.compile(r"^[ \t]*#[ \t]*(?:include|import)\s*([<\"])([^>\"\n]*)[>\"]", re.M)


def includes(src):
    """(offset, delimiter, path) of every #include of the file outside comments (the path read from the text)."""
    code = src.code
    for m in re.finditer(r"^[ \t]*#[ \t]*(?:include|import)\b", code, re.M):
        line_end = src.text.find("\n", m.start())
        line = src.text[m.start():line_end if line_end >= 0 else len(src.text)]
        i = INCLUDE.match(line)
        if i:
            yield m.start(), i.group(1), i.group(2).strip()


# the files of the tree I7 resolves a quoted include against, one per process and root
_TREE = [None]
ROOT = [None]   # the tree's root, set by scan_file for its process


def tree_of(root):
    if _TREE[0] is None or _TREE[0].root != root:
        _TREE[0] = include_spelling.Tree(root)
    return _TREE[0]


def check_i7(src, out):
    if "include" not in src.text and "import" not in src.text:
        return
    tree = tree_of(ROOT[0])
    public = src.rel.startswith("sgcl/")
    for pos, delim, path in includes(src):
        p = path.replace("\\", "/")
        if delim == "<":
            if p.startswith(("./", "../")) or "/../" in p or "/./" in p:
                add(out, src, "I7", pos, "an include relative to the including file (`<%s>`): include it by its path from the root in angle brackets (RULES 5, DESIGN 1024)" % path)
            elif public and p.startswith("src/"):
                add(out, src, "I7", pos, "a public header includes from src/ (`<%s>`): no header in sgcl/ includes anything from src/ (RULES 5)" % path)
            continue
        kind, target = include_spelling.resolve_quoted(tree, src.rel, path)
        if kind == "tree" and public and target.startswith("src/"):
            add(out, src, "I7", pos, "a public header includes from src/ (`\"%s\"`, %s): no header in sgcl/ includes anything from src/ (RULES 5)" % (path, target))
        elif kind == "tree":
            add(out, src, "I7", pos, "a quoted include of a header of the repository (`\"%s\"`): include it by its path from the root in angle brackets, `<%s>` (RULES 5, DESIGN 1024)" % (path, target))
        elif kind == "ambiguous":
            add(out, src, "I7", pos, "a quoted include that names two files of the repository (`\"%s\"`: %s): include the one meant by its path from the root in angle brackets (RULES 5, DESIGN 1024)" % (path, target))


HEADER_LINES = ("// SGCL: a C++20 application platform",)


def check_i8(src, out):
    lead = []
    for line in src.text.lstrip("\ufeff").split("\n", 40)[:40]:
        s = line.strip()
        if not s:
            continue
        if s.startswith("//"):
            lead.append(s)
            continue
        break
    has_name = any(s == "// SGCL: a C++20 application platform" for s in lead)
    has_copyright = any(re.match(r"//.*\bCopyright\b", s) for s in lead)
    spdx = [s for s in lead if re.match(r"//\s*SPDX-License-Identifier:\s*\S", s)]
    has_spdx = bool(spdx)
    if spdx and not re.match(r"//\s*SPDX-License-Identifier:\s*Apache-2\.0\s*$", spdx[0]):
        has_copyright = True   # data under its own licence (DESIGN 469): its copyright stands in NOTICE and licenses/
    if not (has_name and has_copyright and has_spdx):
        missing = [w for w, ok in (("the line `// SGCL: a C++20 application platform`", has_name), ("a copyright line", has_copyright),
                                    ("an `// SPDX-License-Identifier:` line", has_spdx)) if not ok]
        out.append(("I8", 1, "the header block is missing %s in the file's leading comment (DESIGN 281)" % ", ".join(missing), None))


CLASS_WITH_BASES = re.compile(r"(class|struct)\s+((?:\[\[[^\]]*\]\]\s*|alignas\s*\([^()]*\)\s*|SGCL_\w+\s*(?:\([^()]*\))?\s*)*)(\w+)\s*(?:final\s*)?:(?!:)")
MIXIN_BASE = re.compile(r"^\s*(?:(?:public|protected|private|virtual)\s+)*(?:::)?(?:sgcl::)?(?:\w+::)*mixin::(\w+)\s*<")


def check_i9(src, out):
    if ":" not in src.text:
        return
    code = src.plain
    for m in CLASS_WITH_BASES.finditer(code):
        if m.start() and (code[m.start() - 1].isalnum() or code[m.start() - 1] == "_"):
            continue   # the end of another word (subclass)
        if re.search(r"\benum\s+$", code[max(0, m.start() - 12):m.start()]):
            continue
        # the base clause: to the { or ; outside the brackets of template arguments and parentheses
        i, depth, end = m.end(), 0, -1
        while i < len(code) and i < m.end() + 4000:
            ch = code[i]
            if ch in "(<[":
                depth += 1
            elif ch in ")>]":
                depth -= 1
            elif ch in "{;" and depth <= 0:
                end = i
                break
            i += 1
        if end < 0:
            continue
        clause = code[m.end():end]
        bases = [(m.end() + off, b) for off, b in split_top(clause) if b.strip()]
        if len(bases) < 2:
            continue
        for (p1, b1), (p2, b2) in zip(bases, bases[1:]):
            first = p1 + (len(b1) - len(b1.lstrip()))
            second = p2 + (len(b2) - len(b2.lstrip()))
            if "\n" not in code[first:second]:
                add(out, src, "I9", second, "two base classes of %s on one line: one per line (DESIGN 132)" % m.group(3))
                break
        mixins = [x.group(1) for x in (MIXIN_BASE.match(b) for _, b in bases) if x]
        if mixins != sorted(mixins):
            add(out, src, "I9", m.start(3), "the mixin:: bases of %s out of alphabetical order (%s): write %s (DESIGN 132)" % (
                m.group(3), ", ".join(mixins), ", ".join(sorted(mixins))))


WINDOWS_HEADERS = {
    "windows.h", "winsock.h", "winsock2.h", "ws2tcpip.h", "ws2def.h", "mswsock.h", "iphlpapi.h", "bcrypt.h", "ncrypt.h",
    "wincrypt.h", "winternl.h", "ntstatus.h", "ntdef.h", "winnt.h", "windef.h", "winbase.h", "winuser.h", "winerror.h",
    "shlobj.h", "shellapi.h", "objbase.h", "combaseapi.h", "ole2.h", "oleauto.h", "rpc.h", "rpcdce.h", "sddl.h",
    "aclapi.h", "lmcons.h", "psapi.h", "tlhelp32.h", "dbghelp.h", "processthreadsapi.h", "synchapi.h", "fileapi.h",
    "handleapi.h", "memoryapi.h", "sysinfoapi.h", "ioapiset.h", "winioctl.h", "userenv.h", "wtsapi32.h", "dwmapi.h",
    "d3d11.h", "d3d12.h", "dxgi.h", "mmsystem.h", "timeapi.h", "conio.h", "io.h", "direct.h",
}
LEAKING = {"termios.h", "sys/ioctl.h"}
# The compiler's own headers: the intrinsics a public header's inline SIMD path needs, the same on every system
COMPILER_HEADERS = {"arm_neon.h", "arm_acle.h", "arm_fp16.h", "emmintrin.h", "xmmintrin.h", "pmmintrin.h", "tmmintrin.h",
                    "smmintrin.h", "nmmintrin.h", "wmmintrin.h", "immintrin.h", "x86intrin.h", "intrin.h", "cpuid.h"}
# A call of fork() or vfork(), ::fork() too; a member (x.fork(), p->fork()) and a name a class or a template qualifies
# (Job::fork, A<T>::fork) are no call of the system's
FORK = re.compile(r"(?<![\w.>:])(::\s*)?(v?fork)\s*\(\s*\)")
# The words that may stand before a call (return fork();); any other word before the name makes it a declaration
# (int fork();, pid_t ::fork() noexcept)
CALL_WORDS = {"return", "co_return", "co_yield", "co_await", "throw", "else", "case", "do", "not", "and", "or"}


def is_fork_call(code, m):
    """Whether the match of FORK is a call: no word before it but one a call may follow."""
    word = re.search(r"(\w+)\s*$", code[max(0, m.start() - 64):m.start()])
    return not word or word.group(1) in CALL_WORDS


def system_delim(src, delim, path):
    """The delimiter I10 and I14 read an include by (fix round 1 of package 1506): a quoted name that resolves to no
    file of the tree (`#include "unistd.h"`, which the compiler then finds on the system's path) is read as the angled
    name; any other include keeps its own."""
    if delim != '"' or ROOT[0] is None:
        return delim
    kind, _ = include_spelling.resolve_quoted(tree_of(ROOT[0]), src.rel, path)
    return "<" if kind == "unresolved" else delim


def check_i10(src, out):
    public = src.rel.startswith("sgcl/")
    if "include" in src.text:
        for pos, delim, path in includes(src):
            p = path.replace("\\", "/")
            delim = system_delim(src, delim, p)
            low = p.lower()
            if p in LEAKING:
                add(out, src, "I10", pos, "<%s> leaks short macros: own declarations in detail, with a test that the macros do not leak (DESIGN 501)" % p)
            elif public and delim == "<" and (low in WINDOWS_HEADERS or re.match(r"[A-Z]\w*/", p)):
                add(out, src, "I10", pos, "a platform SDK or framework header <%s> in a public header: own extern \"C\" declarations in detail, asm-labelled (DESIGN 306)" % p)
            elif (public and delim == "<" and "/detail/" not in src.rel and p.endswith(".h")
                  and not p.startswith(("sgcl/", "src/", "tests/", ".")) and low not in COMPILER_HEADERS):
                add(out, src, "I10", pos, "a system header <%s> in a public header outside detail/: POSIX and libc headers may stay in detail, the public header declares what it needs (RULES 5, Platform headers)" % p)
    if "fork" in src.text:
        for m in FORK.finditer(src.code):
            if is_fork_call(src.code, m):
                add(out, src, "I10", m.start(), "%s(): child processes start with posix_spawn; the one exception is pty::start on macOS (DESIGN 134, 496)" % m.group(2))


def pascal(name):
    return bool(re.match(r"[A-Z]", name)) and not re.search(r"_[a-z]", name)


TYPE_DECL = re.compile(r"^\s*(?:class|struct|union|enum(?:\s+class|\s+struct)?)\s+(?:\[\[[^\]]*\]\]\s*|alignas\s*" + BAL + r"\s*|SGCL_\w+\s*(?:" + BAL + r")?\s*)*(\w+)\s*(?:final\s*)?(?::(?!:)[^;{]*)?\s*$", re.S)
ALIAS_DECL = re.compile(r"^\s*using\s+(\w+)\s*(?:\[\[[^\]]*\]\]\s*)?=")
TYPEDEF_DECL = re.compile(r"^\s*typedef\b.*?\b(\w+)\s*(?:\[[^\]]*\]\s*)?$", re.S)
GET_DECL = re.compile(r"(?<![\w.>:~])(get_\w+)\s*\(")
STD_GET_NAMES = {
    "get_return_object", "get_return_object_on_allocation_failure", "get_if", "get_id", "get_deleter", "get_allocator",
    "get_stop_token", "get_token", "get_stop_source", "get_future",
}
DECL_BEFORE = re.compile(r"(?:[\w>&*]\s*)$")
NOT_TYPES = {"return", "co_return", "co_yield", "co_await", "throw", "else", "case", "do", "new", "delete", "sizeof",
             "not", "and", "or", "typename", "decltype", "goto", "noexcept", "requires"}
# A type of detail brought into a public namespace under its own name (`using detail::md::mdspan;`): the own
# implementation of a std type (RULES 5, C++23 in a C++20 library), spelled as std spells it.
EXPORT = re.compile(r"^\s*using\s+(::\s*)?((?:\w+\s*::\s*)*detail\s*::\s*(?:\w+\s*::\s*)*\w+)\s*$")
DEFINE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+(\w+)", re.M)


def exports_of(src):
    """The qualified names of detail a header of sgcl/ brings into a public namespace: a using-declaration at the scope
    of a namespace that is no detail one (a function's body, a class and a detail namespace bring nothing into the
    public interface). A qualified name is looked up from the namespace it stands in outwards, so each enclosing
    namespace gives one candidate: `using detail::md::extents;` in sgcl::txt names sgcl::txt::detail::md::extents,
    sgcl::detail::md::extents or detail::md::extents, and a detail type matches one of them exactly."""
    out = set()
    if not src.rel.startswith("sgcl/") or "detail" not in src.text or "using" not in src.text:
        return out
    for seg, _, ch, top, _ in walk_every_branch(src):
        if ch != ";" or top.kind != "ns" or top.detail or "using" not in seg:
            continue
        m = EXPORT.match(seg)
        if not m:
            continue
        name = tuple(w.strip() for w in m.group(2).split("::"))
        prefixes = [()] if m.group(1) else [top.path[:k] for k in range(len(top.path), -1, -1)]
        for pre in prefixes:
            out.add("::".join(pre + name))
    return out


def check_n2(src, out):
    public = src.rel.startswith("sgcl/")
    if "detail" in src.text or (public and "get_" in src.text):
        for seg, start, ch, top, (access, hidden) in walk(src):
            if ch == "}" or top.kind == "other":
                continue
            if top.kind == "ns" and top.detail:
                decl = strip_template_prefix(seg)
                off = len(seg) - len(decl)
                t = TYPE_DECL.match(decl) if ch in "{;" else None
                if t and not pascal(t.group(1)):
                    add(out, src, "N2", start + off + t.start(1), "the detail type `%s` is not PascalCase (RULES 5, Names)" % t.group(1),
                        "::".join(top.path + (t.group(1),)))
                    continue
                a = ALIAS_DECL.match(decl) if ch == ";" else None
                if a and re.search(r"(?:^|::)\s*%s\s*$" % re.escape(a.group(1)), decl[a.end():]):
                    a = None   # `using oid = asn1::oid;`: a public name brought in under its own name, no type of detail
                if a and not pascal(a.group(1)):
                    add(out, src, "N2", start + off + a.start(1), "the detail alias `%s` is not PascalCase (RULES 5, Names)" % a.group(1),
                        "::".join(top.path + (a.group(1),)))
                    continue
            if public and not top.detail and "get_" in seg and (top.kind == "ns" or access != "private") and not hidden:
                for g in GET_DECL.finditer(seg):
                    if g.group(1) in STD_GET_NAMES:
                        continue
                    before = seg[:g.start()].rstrip()
                    if not DECL_BEFORE.search(before):
                        continue
                    word = re.search(r"(\w+)$", before)
                    if word and word.group(1) in NOT_TYPES:
                        continue
                    if "=" in seg[:g.start()] or "(" in seg[:g.start()].split("\n")[-1].split("=")[-1].replace("operator", ""):
                        continue   # a default argument or a call inside a declaration
                    add(out, src, "N2", start + g.start(1), "a public function named `%s`: getters have no get_ (RULES 5, Names)" % g.group(1))
    if public and "define" in src.text:
        for m in DEFINE.finditer(src.code):
            name = m.group(1)
            if not (name.startswith("SGCL_") and name == name.upper()):
                add(out, src, "N2", m.start(), "the macro `%s` of a public header is not SGCL_ in upper case (RULES 5, Names)" % name)


X2_RE = re.compile(r"\balignas\s*\(\s*64\s*\)|\bhardware_(?:destructive|constructive)_interference_size\b")


def check_x2(src, out):
    if "alignas" not in src.text and "interference_size" not in src.text:
        return
    code = src.plain
    for m in X2_RE.finditer(code):
        if m.group(0).startswith("alignas"):
            # the declaration around it: from the last ;, { or } to the next ;, { or =
            a = max(code.rfind(";", 0, m.start()), code.rfind("{", 0, m.start()), code.rfind("}", 0, m.start())) + 1
            b = re.compile(r"[;{=]").search(code, m.end())
            decl = code[a:b.start() if b else len(code)]
            if re.search(r"\bconstexpr\b", decl) or is_const_object(decl):
                continue   # a table nobody writes: alignment for loads, no padding against another thread
        add(out, src, "X2", m.start(), "`%s`: fields written by different threads are padded with config::cache_line_size (128 B on Apple, RULES 6)" % " ".join(m.group(0).split()))


# ---------------------------------------------------------------- classes (H2, S8, E13, R2)

class ClassInfo:
    """A class of the file as the walk reads it: its head and the segments at its own scope."""
    __slots__ = ("name", "qual", "pos", "head", "public", "template", "segs", "body", "end", "_fields")

    def __init__(self, name, qual, pos, head, public, template, body):
        self.name = name          # the class's own name
        self.qual = qual          # its qualified name, inline namespaces left out: ("sgcl", "io", "file")
        self.pos = pos            # the offset of its name in the file
        self.head = head          # the segment that heads it (template prefix, key, name, bases)
        self.public = public      # a namespace that is no detail one, every enclosing class public, the file under no detail/
        self.template = template
        self.segs = []            # (segment, offset, end char, access) at the class's own scope
        self.body = body          # the offset of its {
        self.end = -1             # the offset of its }
        self._fields = None


def classes_of(src):
    """The classes the file defines (cached), in the order of their heads."""
    if src._classes is None:
        src._classes = _classes_of(src)
    return src._classes


def _classes_of(src):
    segs = walk(src)
    out = []
    by_scope = {}
    under_detail_dir = "/detail/" in src.rel
    for i, (seg, start, ch, top, (access, hidden)) in enumerate(segs):
        if top.kind == "class" and id(top) in by_scope:
            c = by_scope[id(top)]
            c.segs.append((seg, start, ch, access))
            if ch == "}":
                c.end = start + len(seg)
        if ch != "{" or top.kind == "other" or i + 1 >= len(segs):
            continue
        new = segs[i + 1][3]
        if new.kind != "class" or new is top:
            continue
        head = class_head(seg)
        if not head:
            continue
        public = (not top.detail and not under_detail_dir and not hidden
                  and (top.kind == "ns" or access in ("public", "protected")))
        c = ClassInfo(head[0], new.qual, start + head[2], seg, public, bool(TEMPLATE_PREFIX.match(seg)), start + len(seg))
        by_scope[id(new)] = c
        out.append(c)
    return out


ACCESS_LABELS = re.compile(r"^\s*(?:(?:public|private|protected)\s*:(?!:)\s*)+")
MEMBER_NOT_FIELD = re.compile(r"\b(?:static|using|typedef|friend|enum|class|struct|union|static_assert|template|concept|operator|requires)\b")
SGCL_MACROS = re.compile(r"\bSGCL_\w+\s*(?:" + BAL + r")?")


def member_text(seg):
    """A member's declaration without its access labels, attributes and SGCL_ macros."""
    s = ACCESS_LABELS.sub("", seg)
    return SGCL_MACROS.sub(" ", ATTRS.sub(" ", s))


FIELD_NAME = re.compile(r"(\w+)\s*(?:\[[^\]]*\]\s*)*(?:=.*|\{.*\})?\s*$", re.S)


def fields_of(c):
    """The non-static data members of a class, cached: [(name, type, has an initializer, access)]; a declaration of
    several names (int a, b;) gives each the first one's type."""
    cached = getattr(c, "_fields", None)
    if cached is not None:
        return cached
    out = []
    for seg, start, ch, access in c.segs:
        if ch != ";":
            continue
        d = member_text(seg)
        if not re.match(r"^\s*(?:[A-Za-z_]|::)", d) or MEMBER_NOT_FIELD.search(d) or not is_variable(d):
            continue   # the rest of a declaration after a brace (f(const options& o = {}) noexcept;) is no field
        first_type = None
        for off, piece in split_top(d):
            m = FIELD_NAME.search(piece)
            if not m:
                continue
            if first_type is None:
                first_type = " ".join(piece[:m.start(1)].split())
            out.append((m.group(1), first_type, bool(re.search(r"[={]", piece[m.end(1):])), access))
    c._fields = out
    return out


TRACKED_TYPE = re.compile(r"^(?:const\s+)?(?:::)?(?:sgcl::)?(?:v1::)?tracked_ptr\s*<")
HANDLE_WORD_FRIEND = re.compile(r"\bfriend\s+(?:(?:struct|class)\s+)?(?:::)?(?:sgcl::)?(?:v1::)?detail::HandleWord\s*$")
HANDLE_WORD_FN = re.compile(r"\b_handle_word\s*\(\s*\)\s*(const\b)?")
BOOL_OPERATOR = re.compile(r"\b(explicit\s+)?operator\s+bool\s*\(")


def handle_word_field(c):
    """The one field of a class whose state is one tracked word, or None."""
    fields = fields_of(c)
    if len(fields) == 1 and TRACKED_TYPE.match(fields[0][1]):
        return fields[0]
    return None


def default_constructor(src, c, field):
    """What the class's default constructor makes: "empty" (the word left null: `= default`, an empty body, an
    implicit one), "state" (it makes one, or a body or an out-of-line definition the file does not show), or None (no
    default constructor: deleted, or other constructors only)."""
    name = re.escape(c.name)
    ctor = re.compile(r"^\s*(?:(?:explicit|constexpr|inline|noexcept)\s+)*" + name + r"\s*\(")
    any_ctor = False
    for seg, start, ch, access in c.segs:
        d = strip_template_prefix(member_text(seg))
        m = ctor.match(d)
        if not m:
            continue
        any_ctor = True
        close = closing(d, m.end() - 1)
        if close < 0 or d[m.end():close].strip():
            continue   # a constructor with parameters
        rest = d[close + 1:]
        if re.search(r"=\s*delete\b", rest):
            return None
        if re.search(r"=\s*default\b", rest):
            return "state" if field[2] else "empty"
        if ch != "{":
            return "state"   # defined out of line: the file does not show it
        brace = start + len(seg)
        end = closing(src.branch, brace, "{}")
        if end < 0 or src.branch[brace + 1:end].strip():
            return "state"
        init = re.search(r":(?!:)(.*)$", rest, re.S)
        if init and not re.fullmatch(r"\s*\w+\s*(?:\(\s*(?:nullptr)?\s*\)|\{\s*(?:nullptr)?\s*\})\s*(?:noexcept\s*)?", init.group(1)):
            return "state"
        return "state" if (field[2] and not init) else "empty"
    if any_ctor:
        return None
    return "state" if field[2] else "empty"


def note_head(src, c):
    """Notes the first line of c's head for mark_for; the offset of c's name."""
    head_start = c.body - len(c.head)
    first = src.line_of(head_start + len(c.head) - len(c.head.lstrip()))
    n = src.line_of(c.pos)
    if first < n:
        src.heads[n] = first
    return c.pos


def check_h2(src, out):
    if not src.rel.startswith("sgcl/") or "/detail/" in src.rel or "tracked_ptr" not in src.text:
        return
    for c in classes_of(src):
        if not c.public or re.search(r"\bunion\b", c.head):
            continue
        field = handle_word_field(c)
        if not field:
            continue
        friend = from_word = equal = False
        explicit_bool = False
        const_word = plain_word = False
        for seg, start, ch, access in c.segs:
            d = member_text(seg)
            if ch == ";" and HANDLE_WORD_FRIEND.search(d):
                friend = True
            for w in HANDLE_WORD_FN.finditer(d):
                if w.group(1):
                    const_word = True
                else:
                    plain_word = True
            if "FromWord" in d and re.search(r"\b%s\s*\(" % re.escape(c.name), d):
                from_word = True
            if re.search(r"\boperator\s*==", d) or re.search(r"\boperator\s*<=>.*=\s*default\b", d, re.S):
                equal = True   # a defaulted <=> declares a defaulted ==
            b = BOOL_OPERATOR.search(d)
            if b and b.group(1):
                explicit_bool = True
        if not equal and re.search(r"\boperator\s*==\s*\(\s*const\s+(?:[\w:]+::)?%s\b" % re.escape(c.name), src.plain):
            equal = True   # a comparison declared beside the class
        missing = []
        if not friend:
            missing.append("`friend struct detail::HandleWord;`")
        if not (const_word and plain_word):
            missing.append("the two `_handle_word()`" if not (const_word or plain_word) else
                           "the %s `_handle_word()`" % ("const" if plain_word else "non-const"))
        if not from_word:
            missing.append("the constructor from `detail::FromWord`")
        if not equal:
            missing.append("`==` (by state identity)")
        if not explicit_bool and default_constructor(src, c, field) == "empty":
            missing.append("`explicit operator bool` (its default constructor leaves it empty)")
        if missing:
            add(out, src, "H2", note_head(src, c), "the class `%s`, one tracked word `%s`, lacks these parts of the handle protocol: %s (RULES 4, Shape of types); "
                "a class meant as a value carries the mark with its reason" % ("::".join(c.qual), field[0], ", ".join(missing)))


DETAIL_NAME = re.compile(r"\bdetail\s*::\s*(\w+)")
REQUIRES_CLAUSE = re.compile(r"\brequires\b")
NOEXCEPT_SPEC = re.compile(r"\b(?:noexcept|explicit)\s*" + BAL)
TYPE_HEAD = re.compile(r"^\s*(?:class|struct|union|enum(?:\s+class|\s+struct)?)\s+(?:\[\[[^\]]*\]\]\s*|alignas\s*" + BAL + r"\s*|SGCL_\w+\s*(?:" + BAL + r")?\s*)*(\w+)")


def skip_constraint(d, i):
    """The end of the constraint expression of a requires clause that starts at i: primaries (a parenthesized
    expression, a name with its template arguments, a requires expression) joined by && and ||."""
    n = len(d)
    while True:
        while i < n and d[i] in " \t\n!":
            i += 1
        if i >= n:
            return n
        if d[i] == "(":
            e = closing(d, i)
            i = n if e < 0 else e + 1
        elif d.startswith("requires", i) and not (i + 8 < n and (d[i + 8].isalnum() or d[i + 8] == "_")):
            i += 8
            while i < n and d[i] in " \t\n":
                i += 1
            if i < n and d[i] == "(":
                e = closing(d, i)
                i = n if e < 0 else e + 1
            while i < n and d[i] in " \t\n":
                i += 1
            if i < n and d[i] == "{":
                e = closing(d, i, "{}")
                i = n if e < 0 else e + 1
        else:
            m = re.compile(r"(?:::)?\w+(?:\s*::\s*(?:template\s+)?\w+)*").match(d, i)
            if not m:
                return i
            i = m.end()
            j = i
            while j < n and d[j] in " \t\n":
                j += 1
            if j < n and d[j] == "<":
                e = closing(d, j, "<>")
                i = n if e < 0 else e + 1
            j = i
            while j < n and d[j] in " \t\n":
                j += 1
            if d.startswith("::", j):   # C<T>::value
                i = j + 2
                continue
        j = i
        while j < n and d[j] in " \t\n":
            j += 1
        if d.startswith("&&", j) or d.startswith("||", j):
            i = j + 2
            continue
        return i


CONSTRAINED_AUTO = re.compile(r"(?:::)?(?:\w+\s*::\s*)*detail\s*::\s*\w+(?:\s*<[^<>;{}]*>)?\s+(?=(?:const\s+)?auto\b)")
DEDUCTION_GUIDE = re.compile(r"^\s*(?:explicit\s+)?(\w+)\s*" + BAL + r"\s*->\s*\1\s*<", re.S)
# A function declarator whose name a class or namespace qualifies (secret_bytes detail::SecretAccess::bytes(...),
# auto json::reader::_co_read(...)): a definition of something declared elsewhere
QUALIFIED_DEFINITION = re.compile(r"(?:^|[\s*&>])(?:\w+(?:<[^<>;{}]*>)?\s*::\s*)+~?\w+\s*\(")


def without_requires(d):
    """d without its requires clauses (they constrain; they name no type of the interface: MIXINS 4 writes a closed
    list as requires detail::OneOf<T, ...>), its noexcept specification and the condition of an explicit(...)."""
    d = NOEXCEPT_SPEC.sub(" ", d)
    out, last = [], 0
    for m in REQUIRES_CLAUSE.finditer(d):
        if m.start() < last:
            continue
        out.append(d[last:m.start()])
        last = skip_constraint(d, m.end())
    out.append(d[last:])
    return "".join(out)


COMPOUND_OPERATOR = re.compile(r"\boperator\s*[-+*/%&|^]?\s*$")


def without_initializers(d):
    """d without what follows a top-level = (a variable's initializer, a default argument) but an alias's type, and
    without a constructor's member initializers (a : after the parameters, at no bracket's depth)."""
    if ALIAS_DECL.match(d):
        return d
    out, depth, i, seen_params = [], 0, 0, False
    n = len(d)
    while i < n:
        ch = d[i]
        if ch in "([{<":
            if ch == "<" and not re.search(r"[\w>]\s*$", d[:i]):
                pass   # an operator <, not a template's arguments
            else:
                depth += 1
        elif ch in ")]}>":
            if ch == ">" and (i and d[i - 1] == "-"):
                pass
            else:
                depth -= 1
                if ch == ")" and depth == 0:
                    seen_params = True
        elif ch == "=" and d[i - 1:i] not in ("=", "!", "<", ">") and d[i + 1:i + 2] != "=" and not COMPOUND_OPERATOR.search(d, 0, i):
            # (operator=, operator+= ... operator^=: the operator's name, no initializer)
            # a default argument stops at its parameter's , or ), an initializer at the end
            j, dd = i + 1, 0
            while j < n:
                c2 = d[j]
                if c2 in "([{":
                    dd += 1
                elif c2 in ")]}":
                    if dd == 0:
                        break
                    dd -= 1
                elif c2 == "," and dd == 0 and depth > 0:
                    break
                j += 1
            if re.match(r"\s*(?:default|delete|0)\s*$", d[i + 1:j]):
                out.append(d[i:j])
            i = j
            continue
        elif ch == ":" and depth == 0 and seen_params and d[i + 1:i + 2] != ":" and d[i - 1:i] != ":":
            break
        out.append(ch)
        i += 1
    return "".join(out)


S8_FUNCTION = "a public function takes and returns the public name, never a `detail` type directly (RULES 4, Types)"
S8_TYPE = "public types are declared in public headers, never under detail/ (RULES 4, Types)"
TYPE_KEY = re.compile(r"^\s*(?:class|struct|union|enum)\b")
SYMBOL_OPERATOR = re.compile(r"\s*(?:\(\s*\)|[^\w\s(]+)")


def top_paren(d, i):
    """The offset of the first ( from i outside template arguments, or -1 (function<R(Args...)> is passed over)."""
    depth, n = 0, len(d)
    while i < n:
        c = d[i]
        if c == "<":
            depth += 1
        elif c == ">" and d[i - 1:i] != "-":
            depth = max(0, depth - 1)
        elif c == "(":
            if depth == 0:
                return i
            e = closing(d, i)
            if e < 0:
                return -1
            i = e
        i += 1
    return -1


def function_parts(d):
    """(head, parameters, tail) of d when it declares a function: the result and the name, the parameter list, then
    the qualifiers and a trailing result; None for an object, a field or a pointer's declarator ((*hook)(...))."""
    op = re.search(r"\boperator\b", d)
    if op:
        s = SYMBOL_OPERATOR.match(d, op.end())   # operator(), operator==; a word after it: a conversion's type
        i = top_paren(d, s.end() if s else op.end())
    else:
        i = top_paren(d, 0)
        if i < 0 or not re.search(r"(?:\w|~\s*\w+)\s*$", d[:i]):
            return None
    if i < 0:
        return None
    e = closing(d, i)
    if e < 0 or re.match(r"^\s*(?:\w+\s*::\s*)*[*&]+\s*(?:const\s+|volatile\s+)*\w*\s*$", d[i + 1:e]):
        return None   # no list, or a pointer's or a reference's declarator: (*hook)(...), (&table)[4]
    return d[:i], d[i + 1:e], d[e + 1:]


def public_function(seg):
    """The signature of the public function a segment declares (its result, name, parameters and trailing result,
    without the template parameter list, the requires clauses, a noexcept or explicit condition, a constrained
    placeholder, default arguments' values and member initializers), or None: a declaration of no function (an alias,
    a using-declaration or directive, a class's head, an object, a field), a friend, a static_assert, a concept, a
    deduction guide, a member defined outside its class."""
    d = member_text(seg)
    if re.search(r"\b(?:friend|static_assert|concept)\b", d) or NAMESPACE_HEAD.search(d):
        return None
    if re.match(r"^\s*(?:using|typedef)\b", d):
        return None   # an alias or a using-declaration: the detail type's public name; a using-directive
    if re.match(r"^\s*(?:&&|\|\||[)\],?:|&*+\-<>=!.])", d) and not re.match(r"^\s*::", d):
        return None   # the rest of an expression after a brace (a concept's requires expression, an initializer)
    d = strip_template_prefix(d)
    if TYPE_KEY.match(d) or class_head(seg):
        return None   # a type's head (its bases) or a forward declaration
    d = without_initializers(CONSTRAINED_AUTO.sub(" ", without_requires(d)))
    if DEDUCTION_GUIDE.match(d):
        return None   # the guide's arguments say how the public type's parameters are deduced
    if re.search(r"::\s*operator\b", d) if re.search(r"\boperator\b", d) else QUALIFIED_DEFINITION.search(d):
        return None   # a member defined outside its class: its declaration in the class is read (operator X(): its type)
    parts = function_parts(d)
    return None if parts is None else "%s(%s)%s" % parts


def check_s8(src, out):
    rel = src.rel
    if not rel.startswith("sgcl/") or "detail" not in src.text:
        return
    under_detail_dir = "/detail/" in rel
    if under_detail_dir:
        # a public type declared in a header under detail/: a definition (or an alias) at the scope of a namespace of
        # sgcl that is no detail one; a forward declaration of a type defined elsewhere declares nothing new
        for seg, start, ch, top, (access, hidden) in walk(src):
            if top.kind != "ns" or top.detail or not top.path or top.path[0] != "sgcl" or ch == "}":
                continue
            d = strip_template_prefix(member_text(seg))
            t = TYPE_HEAD.match(d) if ch == "{" else None
            a = ALIAS_DECL.match(d) if ch == ";" else None
            name = t.group(1) if t else (a.group(1) if a else None)
            if name:
                add(out, src, "S8", start + len(seg) - len(seg.lstrip()), "the public type `%s` is declared in a header under detail/: %s" % ("::".join(top.path + (name,)), S8_TYPE))
        return
    for seg, start, ch, (top, (access, hidden)) in parameter_lists_joined((s, p, c, (t, a)) for s, p, c, t, a in walk(src)):
        if ch == "}" or top.detail or top.kind == "other" or hidden or "detail" not in seg:
            continue
        if top.kind == "class" and access != "public":
            continue   # a private member; a protected one: a program derives from no class of the library but the
                       # providers, whose protected members are the copy operations (MIXINS 6)
        if not top.path or top.path[0] != "sgcl":
            continue   # std's specializations, a program's namespace of an example
        report_s8_function(src, out, seg, start)


def parameter_lists_joined(items):
    """The segments (text, offset, end char, context) with every one that ends at a { inside an open parameter list
    joined to those after it until the list closes: void f(detail::X x = {}); is one declaration, not three segments
    (a braced default argument, a lambda's body). The joined text keeps the first segment's offset and context. A list
    still open where the scope it stands in closes, or at the end, gives its segments back one by one."""
    held, parens, braces = [], 0, 0
    for item in items:
        seg, ch = item[0], item[2]
        if held:
            held.append(item)
            parens += seg.count("(") - seg.count(")")
            if parens <= 0 and braces == 0 and ch != "}":
                yield "".join(s + c for s, _, c, _ in held[:-1]) + seg, held[0][1], ch, held[0][3]
                held = []
                continue
            braces += (ch == "{") - (ch == "}")
            if braces < 0:
                yield from held
                held = []
            continue
        open_parens = seg.count("(") - seg.count(")")
        if ch == "{" and open_parens > 0:
            held, parens, braces = [item], open_parens, 1
            continue
        yield item
    yield from held


def report_s8_function(src, out, seg, start):
    d = public_function(seg)
    m = DETAIL_NAME.search(d) if d else None
    if m:
        at = re.search(r"\bdetail\s*::\s*%s\b" % re.escape(m.group(1)), seg)
        add(out, src, "S8", start + (at.start() if at else len(seg) - len(seg.lstrip())), "a parameter or result of a public function names `detail::%s`: %s" % (m.group(1), S8_FUNCTION))


def check_s8_page(src, out):
    """docs/: a cpp block that is no program (a page's signatures) showing a function whose parameter or result spells
    detail:: (lint_docs' detail reads the programs); each declaration of the block read as check_s8 reads one."""
    if "detail" not in src.text or src.rel.startswith("docs/tools/"):
        return
    for f in FENCE.finditer(src.text):
        if f.group(1) not in ("cpp", "c++", "cxx"):
            continue
        body = re.sub(r"(?m)^[ \t]*#.*$", lambda m: " " * len(m.group(0)), blank(f.group(2)))   # an #include line
        if re.search(r"\bmain\s*\(", body) or "detail" not in body:
            continue
        segments, last = [], 0
        for m in re.finditer(r"[{};]", body + ";"):
            segments.append((body[last:m.start()], last, m.group(0), None))
            last = m.end()
        for seg, start, _, _ in parameter_lists_joined(segments):
            if "detail" in seg:
                report_s8_function(src, out, seg, f.start(2) + start)


# ---------------------------------------------------------------- the codes of two files (E13, R2)
#
# E13 and R2 join what one file declares with what another defines: an error type's text members (sgcl/) with its
# message() written out of line (src/); a handle's state type (sgcl/) with the state's destructor (src/). Each file
# gives its facts; the run joins them and reports at the file the finding names (the message's definition, the
# handle's class), with that file's marks.

ESCAPE_HELPERS = {"escape_controls", "append_escaped_controls"}
TEXT_TYPE = re.compile(r"\b(?:string|string_view|string_slice|u8string|wstring|basic_string|secret_text)\b|\bslice\s*<\s*const\s+char\b")
ERROR_FAMILY = re.compile(r"^\s*using\s+families\s*=.*\bfamily\s*::\s*error\b", re.S)
MESSAGE_DECL = re.compile(r"\bmessage\s*\(\s*\)\s*const\b")
MESSAGE_DEF = re.compile(r"((?:\w+\s*::\s*)+)message\s*\(\s*\)\s*const\b")
# close as the system call alone (::close(fd), close(fd)): a member's close() (x.close(), p->close()) is the member's
# own, a channel's or a queue's, no system resource (DESIGN 1036); request_stop is a member's by nature
RELEASE = re.compile(r"(?:(?:(?<![\w.>:])|(?<=::))(close)|(?:\b|::)(closedir|munmap|dlclose|CloseHandle|UnmapViewOfFile|FindClose|request_stop))\s*\(")
DESTRUCTOR_DEF = re.compile(r"((?:\w+\s*::\s*)+)~(\w+)\s*\(\s*\)")
CLOSE_DECL = re.compile(r"(?<![\w.>:~])close\s*\(")


def qualifier(text):
    return tuple(w.strip() for w in text.split("::") if w.strip())


def candidates(scope_qual, parts):
    """The qualified names a name written in scope_qual may denote, innermost first, as the compiler looks it up."""
    return [tuple(scope_qual[:k]) + tuple(parts) for k in range(len(scope_qual), -1, -1)]


def body_of(src, seg, start):
    """The code between the { that ends seg and its }, or ""."""
    brace = start + len(seg)
    end = closing(src.branch, brace, "{}")
    return src.branch[brace + 1:end] if end > brace else ""


def escaped_by_helper(body, i):
    """Whether the text at i stands among the arguments of an escaping helper, at any depth of calls."""
    depth = 0
    j = i - 1
    while j >= 0:
        ch = body[j]
        if ch == ")":
            depth += 1
        elif ch == "(":
            if depth == 0:
                w = re.search(r"(\w+)\s*$", body[max(0, j - 64):j])
                if w and w.group(1) in ESCAPE_HELPERS:
                    return True
            else:
                depth -= 1
        elif ch in ";{}" and depth == 0:
            return False
        j -= 1
    return False


RANGE_FOR = re.compile(r"\bfor\s*\(\s*[^;:()]*?(\w+)\s*:\s*$")


def unescaped_members(body, names):
    """The text members the body appends (or returns) outside an escaping helper: a use that only asks the size or
    whether it is empty is no append. A container member walked by a range-for (`for (const auto& n : cycle)`) is no
    append itself: its loop variable is read as the member is, from the loop on (DESIGN 1036)."""
    out = []
    for name in names:
        uses = [(name, 0)]
        k = 0
        unescaped = False
        while k < len(uses) and not unescaped:
            word, start = uses[k]
            k += 1
            for m in re.finditer(r"(?<![\w.>:])(?:this\s*->\s*)?%s\b" % re.escape(word), body[start:]):
                at, end = start + m.start(), start + m.end()
                after = body[end:end + 40]
                if re.match(r"\s*\.\s*(?:empty|size|length)\s*\(", after):
                    continue
                loop = RANGE_FOR.search(body[max(0, at - 120):at])
                if loop and re.match(r"\s*\)", after):
                    uses.append((loop.group(1), end))   # the elements, read through the loop variable
                    continue
                if not escaped_by_helper(body, at):
                    unescaped = True
                    break
        if unescaped:
            out.append(name)
    return out


# I12 (DESIGN 1228): an asm label of a declaration, read in the code (the label's literal blanked): the end of the
# declarator (a name, `)`, `]`), then __asm__( ) and the end of the declaration. An inline asm statement has operands
# (`__asm__("" : "+r"(v))`) or stands after `;`, `{` or `}`, and is no label
I12_LABEL = re.compile(r"([\w\]\)])\s*(?:__asm__|__asm|asm)\s*\(\s*\)\s*;")
I12_LITERAL = re.compile(r'"([^"\\]*)"')
I12_FUNCTION = re.compile(r"(\w+)\s*\(")
I12_NOT_NAMES = {"noexcept", "__attribute__", "alignas", "decltype", "throw", "extern", "const", "static", "inline"}
I12_STRING = re.compile(r'"([A-Za-z_]\w*)"')
I12_ADDRESS = re.compile(r"&\s*(?:::\s*)?(?:\w+\s*::\s*)*(\w+)")
# The headers a compatibility test includes beside the library's: a system's (an angled name ending in .h outside the
# tree), not the loader's <dlfcn.h> alone, which declares nothing of the symbol held
I12_NOT_SYSTEM = ("sgcl/", "src/", "tests/", "gtest/", "gmock/", "external/", ".")


def i12_labels(src):
    """[(offset, declared name, the system's symbol)] of the asm labels of a header: the symbol is the label without
    the one leading underscore of a Mach-O name and without a $ variant's suffix (_statfs$INODE64: statfs); a label of
    an ELF system has no underscore (lgamma_r)."""
    out = []
    code = src.code
    for m in I12_LABEL.finditer(code):
        open_at = code.rfind("(", 0, m.end())
        lit = I12_LITERAL.search(src.text, open_at, m.end())
        if not lit or not lit.group(1):
            continue
        label = lit.group(1)
        symbol = (label[1:] if label.startswith("_") else label).split("$")[0]
        start = max(code.rfind(";", 0, m.start(1)), code.rfind("{", 0, m.start(1)), code.rfind("}", 0, m.start(1))) + 1
        decl = re.sub(r"(?m)^[ \t]*#.*$", " ", code[start:m.start(1) + 1])
        name = None
        for f in I12_FUNCTION.finditer(decl):
            if f.group(1) not in I12_NOT_NAMES:
                name = f.group(1)
                break
        if name is None:
            words = [w for w in re.findall(r"[A-Za-z_]\w*", decl) if w not in I12_NOT_NAMES]
            name = words[-1] if words else None
        if name:
            out.append((m.start(1), name, symbol))   # reported at the label's line, where its mark stands
    return out


def i12_holder(src):
    """A test's facts for I12, or None when it includes no header of the library or no system header: (the headers
    of the library it includes, the words of its code, the identifiers it holds as string literals (a dlsym's name),
    the names it takes the address of, whether it calls dlsym)."""
    ours, system = set(), False
    for _, delim, path in includes(src):
        p = path.replace("\\", "/")
        if delim != "<":
            continue
        if p.startswith(("sgcl/", "src/")):
            ours.add(p)
        elif p.endswith(".h") and not p.startswith(I12_NOT_SYSTEM) and p != "dlfcn.h" and p.lower() not in COMPILER_HEADERS:
            system = True
    if not ours or not system:
        return None
    words = frozenset(re.findall(r"[A-Za-z_]\w*", src.plain))
    strings = frozenset(I12_STRING.findall(src.text))
    addresses = frozenset(m.group(1) for m in I12_ADDRESS.finditer(src.plain))
    return frozenset(ours), words, strings, addresses, "dlsym" in words


# I14 (package 1506): the headers of ISO C (C17 and C23), which are no platform headers (RULES 5, Platform headers)
C_STANDARD = {
    "assert.h", "complex.h", "ctype.h", "errno.h", "fenv.h", "float.h", "inttypes.h", "iso646.h", "limits.h",
    "locale.h", "math.h", "setjmp.h", "signal.h", "stdalign.h", "stdarg.h", "stdatomic.h", "stdbit.h", "stdbool.h",
    "stdckdint.h", "stddef.h", "stdint.h", "stdio.h", "stdlib.h", "stdnoreturn.h", "string.h", "tgmath.h", "threads.h",
    "time.h", "uchar.h", "wchar.h", "wctype.h",
}
# the compiler's own headers beyond the intrinsics I10 lists: its runtime's ABI and the pointer authentication
I14_COMPILER = {"cxxabi.h", "unwind.h", "ptrauth.h", "arm_sve.h", "arm_sme.h", "arm_bf16.h"}


def i14_platform(delim, path):
    """Whether an include of a header of a detail/ directory of sgcl/ names a platform header I14 reports: an angled
    name outside the tree with an extension, none of ISO C's nor the compiler's, nor one I10 reports there (an SDK or
    framework header, <termios.h>, <sys/ioctl.h>)."""
    low = path.lower()
    return (delim == "<" and "." in path.rsplit("/", 1)[-1] and not path.startswith(("sgcl/", "src/", "tests/", "."))
            and low not in C_STANDARD and low not in COMPILER_HEADERS and low not in I14_COMPILER
            and not low.startswith("sanitizer/") and path not in LEAKING and low not in WINDOWS_HEADERS
            and not re.match(r"[A-Z]\w*/", path))


def facts_of(src, codes, marks):
    """The facts of the file for the codes of two files: {"classes": [qual], "errors": {qual: [text members]},
    "messages": [...], "handles": [...], "releases": [...], "labels": [...], "holder": (...) or None, "edges":
    [headers of sgcl/ it includes], "platform": [...]}."""
    f = {"classes": [], "errors": {}, "messages": [], "handles": [], "releases": [], "labels": [], "holder": None,
         "edges": [], "platform": []}
    if not src.rel.endswith(CPP_EXT):
        return f
    e13 = "E13" in codes and "message" in src.text
    r2 = "R2" in codes

    def where(pos):
        n = src.line_of(pos)
        k = mark_for(src, marks, n)
        return n, " ".join(src.line_text(n).split()), k, marks.get(k) if k else None

    if "I14" in codes and src.rel.startswith("sgcl/") and "include" in src.text:
        for pos, delim, path in includes(src):
            p = path.replace("\\", "/")
            delim = system_delim(src, delim, p)
            if delim == '"' and not p.startswith("sgcl/"):
                p = os.path.normpath(os.path.join(os.path.dirname(src.rel), p)).replace("\\", "/")
            if p.startswith("sgcl/"):
                f["edges"].append(p)
            elif "/detail/" in src.rel and i14_platform(delim, p):
                f["platform"].append((p,) + where(pos))

    if "I12" in codes:
        if src.rel.startswith("tests/"):
            if "#" in src.text and "include" in src.text:
                f["holder"] = i12_holder(src)
        elif "asm" in src.text and src.rel.endswith(I11_HEADERS):
            f["labels"] = [(name, symbol) + where(pos) for pos, name, symbol in i12_labels(src)]
    if not (e13 or r2):
        return f

    for c in classes_of(src):
        f["classes"].append(c.qual)
        if e13 and any(ch == ";" and ERROR_FAMILY.match(member_text(seg)) for seg, _, ch, _ in c.segs):
            f["errors"][c.qual] = [n for n, t, _, _ in fields_of(c) if TEXT_TYPE.search(t) and "char*" not in t.replace(" ", "")]
            for seg, start, ch, access in c.segs:
                m = MESSAGE_DECL.search(seg)
                if ch == "{" and m and not re.search(r"::\s*message", seg):
                    f["messages"].append(([c.qual], body_of(src, seg, start)) + where(start + m.start()))
        if r2 and c.public and src.rel.startswith("sgcl/") and "/detail/" not in src.rel:
            field = handle_word_field(c)
            st = re.match(r"(?:const\s+)?(?:::)?(?:sgcl::)?tracked_ptr\s*<\s*(?:const\s+)?((?:\w+\s*::\s*)*\w+)\s*>", field[1]) if field else None
            if st:
                has_close = any(access == "public" and CLOSE_DECL.search(member_text(seg)) for seg, _, ch, access in c.segs if ch in ";{")
                f["handles"].append((c.qual, candidates(c.qual, qualifier(st.group(1))), has_close) + where(note_head(src, c)))
        if r2:
            for seg, start, ch, access in c.segs:
                if ch == "{" and re.search(r"~\s*%s\s*\(\s*\)" % re.escape(c.name), seg):
                    r = RELEASE.search(body_of(src, seg, start))
                    if r:
                        f["releases"].append(([c.qual], r.group(1) or r.group(2)))
    for seg, start, ch, top, _ in walk(src):
        if ch != "{" or top.kind != "ns":
            continue
        if e13 and "message" in seg:
            m = MESSAGE_DEF.search(seg)
            if m:
                f["messages"].append((candidates(top.qual, qualifier(m.group(1))), body_of(src, seg, start)) + where(start + m.start()))
        if r2 and "~" in seg:
            m = DESTRUCTOR_DEF.search(seg)
            if m:
                r = RELEASE.search(body_of(src, seg, start))
                if r:
                    f["releases"].append((candidates(top.qual, qualifier(m.group(1))), r.group(1) or r.group(2)))
    return f


def join_facts(results, codes):
    """The findings of E13, R2 and I12: {rel: [row]}, rows as scan_file makes them."""
    defined = set()
    errors = {}
    for r in results:
        facts = r[5]
        defined.update(facts["classes"])
        errors.update(facts["errors"])

    def resolve(cands, known):
        for q in cands:
            if q in known:
                return q
        return None

    out = collections.defaultdict(list)
    if "E13" in codes:
        for r in results:
            for cands, body, line, text, k, reason in r[5]["messages"]:
                q = resolve(cands, errors)
                if q is None:
                    continue
                raw = unescaped_members(body, errors[q])
                if raw:
                    what = "the message() of the error `%s` writes its text member%s %s without escape_controls/append_escaped_controls (src/core/detail/text_checks.cpp): text from outside goes into it through detail::escape_controls, which keeps valid UTF-8 and writes as \\xHH what a terminal or a log would act on (control characters, the controls of bidirectional text, line and paragraph separators) and bytes that are not UTF-8 (RULES 4, Errors); a text escaped where it was stored carries the mark naming that place" % (
                        "::".join(q), "s" if len(raw) > 1 else "", ", ".join("`%s`" % n for n in raw))
                    out[r[0]].append(("E13", line, what, text, k, reason, None))
    if "R2" in codes:
        releases = {}
        for r in results:
            for cands, what in r[5]["releases"]:
                q = resolve(cands, defined)
                if q is not None:
                    releases.setdefault(q, what)
        for r in results:
            for qual, cands, has_close, line, text, k, reason in r[5]["handles"]:
                q = resolve(cands, defined)
                if q is None or q not in releases or has_close:
                    continue
                what = "the handle `%s` has no close() while its state `%s` releases a system resource in its destructor (%s()): a public type holding a system resource releases it explicitly, never at its collection (RULES 3.13)" % (
                    "::".join(qual), "::".join(q), releases[q])
                out[r[0]].append(("R2", line, what, text, k, reason, None))
    if "I12" in codes:
        holders = [r[5]["holder"] for r in results if r[5]["holder"]]
        for r in results:
            labels = r[5]["labels"]
            if not labels:
                continue
            names = {name for name, *_ in labels}
            # the tests that include the header and a system header and compare an address: dlsym, or & of one of
            # the header's declarations
            tests = [h for h in holders if r[0] in h[0] and (h[4] or names & h[3])]
            for name, symbol, line, text, k, reason in labels:
                if any(name in words and (symbol in words or symbol in strings) for _, words, strings, _, _ in tests):
                    continue
                what = "the declaration `%s`, asm-labelled to the system's `%s`, is held by no compatibility test: a test of tests/ that includes this header and the system's (not <dlfcn.h> alone), names `%s` and `%s` (as code, the SDK's declaration, or as dlsym's string) and compares an address (dlsym, or & of a declaration of the header) (RULES 5, Platform headers; DESIGN 306, 1228); a label of another system's build carries the mark naming the machine that tests it" % (
                    name, symbol, name, symbol)
                out[r[0]].append(("I12", line, what, text, k, reason, None))
    if "I14" in codes:
        # the headers of sgcl/ that include each one, to find the public headers that reach a platform header
        included_by = collections.defaultdict(set)
        for r in results:
            for e in r[5]["edges"]:
                included_by[e].add(r[0])
        reach = {}

        def public_reaching(rel):
            if rel not in reach:
                seen, todo = {rel}, [rel]
                while todo:
                    for a in included_by.get(todo.pop(), ()):
                        if a not in seen:
                            seen.add(a)
                            todo.append(a)
                reach[rel] = sorted(x for x in seen if "/detail/" not in x)
            return reach[rel]

        for r in results:
            for path, line, text, k, reason in r[5]["platform"]:
                public = public_reaching(r[0])
                by = ("%d header%s of sgcl/ outside detail/ reach%s it, the first <%s>, and bring <%s> into every program that includes %s" % (
                    len(public), "s" if len(public) > 1 else "", "" if len(public) > 1 else "es", public[0], path,
                    "them" if len(public) > 1 else "it")) if public else "no header of sgcl/ outside detail/ reaches it"
                what = "the platform header <%s> in a header of detail/ of sgcl/: %s; platform headers are seen only by the compiled library: the system's calls through own extern \"C\" declarations, asm-labelled, or the body moved to .cpp (RULES 5, Platform headers; DESIGN 1265)" % (
                    path, by)
                out[r[0]].append(("I14", line, what, text, k, reason, None))
    return out


# I13 (DESIGN 1231): a declaration with C linkage in a header of sgcl/ is one entity with every C declaration of its
# name a program, a C library it links or a later SDK makes, in whatever namespace; the library's own names start with
# `sgcl_` (the system's C name after it, its leading underscores dropped: a C++ identifier holding `__` is reserved),
# the asm label binding the system's symbol. Read: every `extern "C"` (its literal read in the text) with the
# declaration after it or the block it opens, and every asm-labelled declaration outside such a block (I12's
# reading); an inline asm statement is no declaration. A block is one finding at its `extern "C"` line naming every
# name in it that is not the library's, so a mark there covers the block (the Windows declarations, the SDK's own
# under the SDK's names); a name added later to a marked block is not reported. A macro of the library's (SGCL_...)
# is taken as spelling a library name (SGCL_ABI_SYMBOL: sgcl_abi_...).
I13_EXTERN = re.compile(r"\bextern\b")
I13_C = re.compile(r'\s*"C"')
I13_WRAPPERS = re.compile(r"\b(?:__declspec|__attribute__|__asm__|__asm|asm|alignas)\s*\(")
I13_NOT_NAMES = I12_NOT_NAMES | {"__stdcall", "__cdecl", "__fastcall", "__vectorcall", "void", "bool", "char", "int", "long",
                                 "short", "signed", "unsigned", "float", "double", "struct", "volatile", "SGCL_API"}


def i13_without_wrappers(decl):
    """The declaration without __declspec(...), __attribute__((...)), an asm label and alignas(...): balanced
    parentheses blanked, so that their contents name nothing."""
    out = decl
    for m in reversed(list(I13_WRAPPERS.finditer(decl))):
        depth, i = 0, m.end() - 1
        while i < len(decl):
            if decl[i] == "(":
                depth += 1
            elif decl[i] == ")":
                depth -= 1
                if depth == 0:
                    break
            i += 1
        out = out[:m.start()] + " " * (i + 1 - m.start()) + out[i + 1:]
    return out


def i13_name(decl):
    """The name a declaration declares: the word before its first parameter list, or its last word (an object)."""
    decl = i13_without_wrappers(decl)
    for f in I12_FUNCTION.finditer(decl):
        if f.group(1) not in I13_NOT_NAMES:
            return f.group(1)
    words = [w for w in re.findall(r"[A-Za-z_]\w*", decl.split("=")[0]) if w not in I13_NOT_NAMES]
    return words[-1] if words else None


def i13_ours(name):
    return name.startswith("sgcl_") or name.startswith("SGCL_")


def check_i13(src, out):
    if not src.rel.startswith("sgcl/") or not src.rel.endswith(I11_HEADERS) or ("extern" not in src.text and "asm" not in src.text):
        return
    code = src.plain
    blocks = []   # the (start, end) of every extern "C" block and declaration
    for m in I13_EXTERN.finditer(code):
        if not I13_C.match(src.text, m.end()):
            continue
        at = m.end() + len(I13_C.match(src.text, m.end()).group(0))
        rest = re.match(r"\s*", code[at:])
        at += rest.end()
        if at < len(code) and code[at] == "{":
            depth, i = 0, at
            while i < len(code):
                if code[i] == "{":
                    depth += 1
                elif code[i] == "}":
                    depth -= 1
                    if depth == 0:
                        break
                i += 1
            body = code[at + 1:i]
            names = []
            for decl in body.split(";"):
                if not decl.strip():
                    continue
                name = i13_name(decl)
                if name and not i13_ours(name) and name not in names:
                    names.append(name)
            blocks.append((m.start(), i))
            if names:
                add(out, src, "I13", m.start(), "the extern \"C\" block declares %s: a C-linkage name is one entity in every namespace, so a program's, a C library's or a later SDK's declaration of it meets the library's; name it `sgcl_` and the system's C name (its leading underscores dropped: a C++ identifier holding `__` is reserved), the asm label binding the system's symbol (RULES 5, Platform headers; DESIGN 306, 1228, 1231); a block that is the SDK's own declarations under the SDK's names (Windows: MSVC has no asm label) carries the mark" % ", ".join("`%s`" % n for n in names))
        else:
            end = len(code)
            for ch in ";{":
                j = code.find(ch, at)
                if j != -1:
                    end = min(end, j)
            blocks.append((m.start(), end))
            name = i13_name(code[at:end])
            if name and not i13_ours(name):
                add(out, src, "I13", m.start(), "the extern \"C\" declaration of `%s`: a C-linkage name is one entity in every namespace, so a program's, a C library's or a later SDK's declaration of it meets the library's; name it `sgcl_` and the system's C name (its leading underscores dropped: a C++ identifier holding `__` is reserved), the asm label binding the system's symbol (RULES 5, Platform headers; DESIGN 306, 1228, 1231)" % name)
    if "asm" in src.text:
        for pos, name, symbol in i12_labels(src):
            if any(a <= pos <= b for a, b in blocks) or i13_ours(name):
                continue
            add(out, src, "I13", pos, "the asm-labelled declaration `%s` (the system's `%s`): name it `sgcl_%s` (its leading underscores dropped: a C++ identifier holding `__` is reserved), the label kept, so that no declaration of the C name meets it (RULES 5, Platform headers; DESIGN 306, 1228, 1231)" % (name, symbol, symbol.lstrip("_")))


# A function whose name says it verifies, opens or releases: the declarator's name at a word's start, then its
# parameters. A qualified name (x::verify, a definition outside the class) carries the attribute where it is declared
E12_NAME = re.compile(r"(?<![\w.>:~])((?:verify|open|release)\w*)\s*\(")
E12_NOT_RESULT = re.compile(r"\b(?:void|operator|return|co_return|co_await|throw|new|delete|sizeof|decltype|noexcept|requires)\s*$")


def check_e12(src, out):
    if not src.rel.startswith("sgcl/") or not re.search(r"\b(?:verify|open|release)", src.text):
        return
    for seg, start, ch, top, (access, hidden) in walk(src):
        if ch not in ";{" or top.kind == "other" or top.detail or hidden:
            continue
        if top.kind == "class" and access == "private":
            continue
        m = E12_NAME.search(seg)
        if not m:
            continue
        if "nodiscard" in seg[:m.start()]:
            continue
        before = ATTRS.sub(" ", strip_template_prefix(seg[:m.start()])).rstrip()
        # the access label the segment may start with is no part of the declaration
        before = ACCESS.sub(" ", before).rstrip()
        if not before or not DECL_BEFORE.search(before) or E12_NOT_RESULT.search(before):
            continue   # a call, a constructor's initializer, a function returning nothing
        if "=" in before or "(" in before:
            continue   # a default argument, a call inside a declaration or an initializer
        word = re.search(r"(\w+)$", before)
        if word and word.group(1) in NOT_TYPES | {"using", "namespace", "struct", "class", "union", "enum", "friend"}:
            continue
        close = closing(seg, m.end() - 1)
        if close >= 0 and re.match(r"[^;{]*=\s*delete\b", seg[close + 1:]):
            continue   # a deleted overload is never called
        add(out, src, "E12", start + m.start(1), "the public function `%s` has no [[nodiscard]]: a verification, an open or a release whose result is dropped is a hole (RULES 4, Errors)" % m.group(1))


# A functional cast to tracked_ptr<void> or tracked_ptr<const void> with an argument: a temporary word built for the
# use (DESIGN 1019). The argument is read from the blanked code: an empty pair, nullptr first, a function pointer
# type (`(*`) and a raw pointer (`this`, `&x`: no tracked_ptr exists to pass) are no temporary of an object; a placement new (`new (place) tracked_ptr<void>(x)`) builds the word
# where it lives
P3_RE = re.compile(r"(?<![\w:])(?:sgcl::|::sgcl::)?tracked_ptr\s*<\s*(?:const\s+)?void\s*>\s*\(\s*(?!\)|\*|&|nullptr\b|this\b)")
P3_NEW = re.compile(r"\bnew\s*(?:" + BAL + r")?\s*(?:::)?(?:sgcl::)?$")


def check_p3(src, out):
    if "void" not in src.text or "tracked_ptr" not in src.text:
        return
    code = src.code
    for m in P3_RE.finditer(code):
        if P3_NEW.search(code, max(0, m.start() - 200), m.start()):
            continue
        add(out, src, "P3", m.start(), "a temporary tracked_ptr<void>/tracked_ptr<const void> spelled at a use: pass the object itself, which a const tracked_ptr<const void>& binds through the conversion operator (RULES 3.5, DESIGN 1019)")


# O1: a binary + or += (after an operand's end) whose other side is a span read in nanoseconds: d.nanoseconds() at the
# end of a postfix operand (s->cfg.timeout.nanoseconds()), or a std::chrono::nanoseconds(d) made at the sum; and
# d.nanoseconds() followed by a binary +. The helper's own file is not read
O1_DIRS = ("sgcl/net/", "src/net/")
O1_HELPER = "src/net/detail/deadline.h"
O1_OPERAND = r"[\w:]+(?:\s*(?:\.|->)\s*\w+(?:\s*" + BAL + r")?|\s*\[[^\]\n]*\]|\s*" + BAL + r")*"
O1_RES = (re.compile(r"(?<=[\w)\]])\s*\+=?\s*" + O1_OPERAND + r"\s*(?:\.|->)\s*nanoseconds\s*\(\s*\)"),
          re.compile(r"(?:\.|->)\s*nanoseconds\s*\(\s*\)\s*\+(?![+])"),
          re.compile(r"(?<=[\w)\]])\s*\+=?\s*(?:std::)?chrono::nanoseconds\s*\("))


def check_o1(src, out):
    if not src.rel.startswith(O1_DIRS) or src.rel == O1_HELPER or "nanoseconds" not in src.text:
        return
    code = src.code
    for r in O1_RES:
        for m in r.finditer(code):
            add(out, src, "O1", m.start(), "a span added to a point in nanoseconds as a plain sum overflows at duration::max() (a limit of none fires at once): add through net::detail::deadline_after, which saturates (DESIGN 1091)")


# G5 (package 1149): a public fields struct of sgcl/ declaring max_connections whose body declares no
# max_connections_per_address: a server's cap of its connections without one client's share of it (RULES 5, The
# group rules: "A store filled by any client's requests has a per-client share of its cap"; DESIGN 1040, 1098,
# 1102). The fields are read at the scope of one class body (a nested struct is its own), its public part, outside
# a detail namespace and detail/; a field initialised by `=`, by braces or not at all
G5_FIELD = re.compile(r"\bmax_connections\s*(?:=[^=]|\{|$)")
G5_SHARE = re.compile(r"\bmax_connections_per_address\b")
# a constant of the class, not a field: `static constexpr size_t max_connections = 4;`, `static const int ...`,
# `static int const ...` (fix round 1 of package 1149, D6)
G5_STATIC = re.compile(r"\bstatic\b")
CONST_SPEC = re.compile(r"\bconst(?:expr)?\b")


def check_g5(src, out):
    if "max_connections" not in src.text or "/detail/" in src.rel:
        return
    caps, shared = {}, set()
    for seg, start, ch, top, (access, hidden) in walk(src):
        if top.kind != "class" or top.detail or hidden or access != "public" or ch not in ";{":
            continue
        if G5_SHARE.search(seg):
            shared.add(id(top))
        m = G5_FIELD.search(seg)
        if m and G5_STATIC.search(seg[:m.start()]) and CONST_SPEC.search(seg[:m.start()]):
            continue
        if m and ch in ";{" and "(" not in seg[:m.start()]:
            caps.setdefault(id(top), []).append((start + m.start(), top.name))
    for key, places in caps.items():
        if key in shared:
            continue
        for pos, name in places:
            add(out, src, "G5", pos, "`%s` caps its connections with max_connections and gives no client a share of it (no max_connections_per_address beside it): one address may take every connection (RULES 5, The group rules; DESIGN 1040, 1098, 1102)" % (name or "the fields struct"))


# I11 (package 1149): a function-local static in a header of sgcl/ or src/ (every function body a header holds is
# inline, a template's or static in each unit): the library, a test that includes the header and links the shared
# library, and a program each get a copy of the object, so state meant to be one (a pool, a hub, a memo) is one per
# image (DESIGN 1107: the mDNS hub; dns_tls.h's DotPool, doh.h's DohPool, chunks.h's ChunkPool,
# x509_revocation_state.h's memo, concurrent/intern.h's template). Not read: a static constexpr or static const,
# `const` before the type or after it (`static int const`; a constant: two copies hold the same value), a static member of a class (I6's in sgcl/), and a function marked
# SGCL_VISIBLE (the images share its one definition by its default visibility: the engine's deliberate form)
I11_STATIC = re.compile(r"^\s*(?:\[\[[^\]]*\]\]\s*)*(?:(?:inline|constinit|thread_local)\s+)*static\b"
                        r"(?:\s+(?:inline|constinit|thread_local))*\s+(?!(?:inline\s+|constinit\s+|thread_local\s+)*(?:const|constexpr)\b)")
I11_HEADERS = (".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp")


def check_i11(src, out):
    if not src.rel.endswith(I11_HEADERS) or "static" not in src.text:
        return
    # each scope of a body: the head of the segment that opened it and the scope it stands in, so that a static is
    # read with its function's head (a function marked SGCL_VISIBLE, whose one definition the images share by its
    # default visibility, is the deliberate form: not reported)
    heads, last = {}, None
    for seg, start, ch, top, _ in walk(src):
        if id(top) not in heads and last is not None:
            heads[id(top)] = last
        last = (seg, top) if ch == "{" else last
        if top.kind != "other" or ch not in ";{":
            continue
        m = I11_STATIC.match(seg)
        if not m or "(" in seg[:m.end()]:
            continue
        # the specifiers before the declarator holding `const` after the type (`static int const j = 4;`): a constant
        # too (fix round 1 of package 1149, D6); a template's arguments and a pointer's `* const` are not the
        # declaration's specifiers
        specifiers = re.split(r"[=({\[;]", seg[m.end():], maxsplit=1)[0]
        while re.search(r"<[^<>]*>", specifiers):
            specifiers = re.sub(r"<[^<>]*>", " ", specifiers)
        specifiers = re.split(r"[*&]", specifiers, maxsplit=1)[0]
        if CONST_SPEC.search(specifiers):
            continue
        head, scope = heads.get(id(top), ("", None))
        while scope is not None and scope.kind == "other" and id(scope) in heads:
            head, scope = heads[id(scope)]
        if "SGCL_VISIBLE" in head:
            continue
        add(out, src, "I11", start + len(seg) - len(seg.lstrip()), "a function-local static in a header: every image that compiles the function (the library, a test, a program) holds its own copy, so state meant to be one is one per image; define it once in a .cpp of the library (DESIGN 1107)")


# W6 (package 1149): a loop that takes a word by an exchange of a constant (a lock: `while (f.exchange(true))`) or by
# a compare-exchange whose expected value its body sets back to a constant (`e = false;`), whose condition is that
# call alone (negated or compared with a constant) and whose body does nothing but pause (os::spin_pause, a
# Backoff's call, _mm_pause, __builtin_ia32_pause, __yield), set the expected value back, or wait on a load of the
# word with the same pauses (test and test-and-set), or nothing: no park, no yield, no bound, so waiters burn whole
# quanta while the holder has no core (DESIGN 1120, 1123: ParkLock replaced such loops). A compare-exchange that keeps
# what its failure loaded (a lock-free retry, which fails only when another thread made progress) is no lock
W6_PAUSE = r"(?:[\w:]*::)?(?:spin_pause|_mm_pause|__builtin_ia32_pause|__yield|cpu_relax|backoff|pause)\s*\(\s*\)\s*;"
W6_CONST = r"(?:true|false|nullptr|-?\d+[uUlL]*|[A-Z]\w*|[\w:]+::[A-Z]\w*)"
W6_EXCHANGE = re.compile(r"^\s*(!\s*)?\(?\s*[\w.\->\[\]]+\s*(?:\.|->)\s*exchange\s*\(\s*" + W6_CONST + r"\s*(?:,[^()]*)?\)\s*\)?\s*(?:(?:==|!=)\s*" + W6_CONST + r")?\s*$")
W6_CAS = re.compile(r"^\s*!\s*[\w.\->\[\]]+\s*(?:\.|->)\s*compare_exchange_(?:weak|strong)\s*\(\s*(\w+)\s*,\s*" + W6_CONST + r"\s*(?:,[^()]*)?\)\s*$")
W6_LOOP = re.compile(r"\b(while|for|do)\b")


def w6_body_only_waits(body, reset):
    """Whether a loop's body does nothing but pause, set `reset` back to a constant, or wait on a load with pauses."""
    rest = body
    rest = re.sub(r"\bwhile\s*\(\s*[\w.\->\[\]]+\s*(?:\.|->)\s*load\s*" + BAL + r"\s*\)\s*(?:\{(?:\s*" + W6_PAUSE + r")*\s*\}|" + W6_PAUSE + r")", " ", rest)
    rest = re.sub(W6_PAUSE, " ", rest)
    if reset:
        rest = re.sub(r"\b" + re.escape(reset) + r"\s*=\s*" + W6_CONST + r"\s*;", " ", rest)
    return not re.sub(r"[\s{};]", "", rest)


def w6_ends_do(code, pos):
    """Whether the `while` at pos closes a `do { ... }`: the brace before it opened right after a `do`."""
    k = len(code[:pos].rstrip()) - 1
    if k < 0 or code[k] != "}":
        return False
    depth = 0
    for i in range(k, max(-1, k - 20000), -1):
        if code[i] == "}":
            depth += 1
        elif code[i] == "{":
            depth -= 1
            if depth == 0:
                return re.search(r"\bdo\s*$", code[max(0, i - 40):i]) is not None
    return False


def check_w6(src, out):
    if "exchange" not in src.text:
        return
    code = src.branch
    for m in W6_LOOP.finditer(code):
        kw = m.group(1)
        at = m.end()
        if kw == "do":
            b = re.compile(r"\s*\{").match(code, at)
            if not b:
                continue
            close = closing(code, b.end() - 1, "{}")
            if close < 0:
                continue
            body = code[b.end():close]
            w = re.compile(r"\s*while\s*\(").match(code, close + 1)
            if not w:
                continue
            cend = closing(code, w.end() - 1)
            if cend < 0:
                continue
            cond = code[w.end():cend]
        else:
            if kw == "while" and w6_ends_do(code, m.start()):
                continue   # the end of a do ... while, read at its do
            p = re.compile(r"\s*\(").match(code, at)
            if not p:
                continue
            cend = closing(code, p.end() - 1)
            if cend < 0:
                continue
            cond = code[p.end():cend]
            if kw == "for":
                parts = cond.split(";")
                if len(parts) != 3:
                    continue
                cond = parts[1]
            b = re.compile(r"\s*\{").match(code, cend + 1)
            if b:
                close = closing(code, b.end() - 1, "{}")
                if close < 0:
                    continue
                body = code[b.end():close]
            else:
                semi = code.find(";", cend + 1)
                if semi < 0:
                    continue
                body = code[cend + 1:semi + 1]
        if "exchange" not in cond:
            continue
        reset = None
        if W6_EXCHANGE.match(cond) and "compare_exchange" not in cond:
            kind = "an exchange of a constant"
        else:
            c = W6_CAS.match(cond)
            if not c:
                continue
            reset = c.group(1)
            if not re.search(r"\b" + re.escape(reset) + r"\s*=\s*" + W6_CONST + r"\s*;", body):
                continue   # a lock-free retry: the failure's load is the next expected value
            kind = "a compare-exchange whose expected value the body sets back"
        if not w6_body_only_waits(body, reset):
            continue
        add(out, src, "W6", m.start(), "a lock taken by %s in a loop that only pauses: no park, no yield, no bound, so its waiters burn whole quanta while the holder has no core; take a ParkLock (sgcl/core/detail/park_lock.h; DESIGN 1120, 1123)" % kind)


# L2: a string literal ending in localhost: (alone, after a scheme and userinfo, a space or a quote) joined to what follows by +, the
# literal's closing parentheses aside ("localhost:" + port, sgcl::string("localhost:") + port), or the literal
# "localhost" an argument of a member call .at(...) or .url(...) (-> too). The literals are read from the text (a
# literal of the blank code is spaces), the code after them and the parentheses around them from the blank code, so a
# comment that spells either form is none
L2_TAIL = re.compile(r'(?:"|[\s/@\'=])localhost:"$')
L2_HOST = '"localhost"'
L2_AFTER = re.compile(r"[\s)]*\+(?![+=])")
L2_CALL = re.compile(r"(?:\.|->)\s*(at|url)\s*$")


def l2_call_of(code, pos):
    """The name of the call whose parentheses hold pos, when it is a member call, or None."""
    depth = 0
    i = pos - 1
    while i >= 0:
        c = code[i]
        if c == ")":
            depth += 1
        elif c == "(":
            if depth == 0:
                m = L2_CALL.search(code, 0, i)
                return m.group(1) if m else None
            depth -= 1
        elif c in ";{}" and depth == 0:
            return None
        i -= 1
    return None


def check_l2(src, out):
    if "localhost" not in src.text:
        return
    code = src.code
    for m in TOKENS.finditer(src.text):
        lit = m.group(0)
        if not lit.startswith('"') or "localhost" not in lit:
            continue
        if L2_TAIL.search(lit):
            if L2_AFTER.match(code, m.end()):
                add(out, src, "L2", m.start(), "the name localhost at a port joined at run time: ::1 comes first, where another listener at that port wins the race; dial the listener's address (tests/net/loopback_target.h), the name by the client's option; a place whose point is the name holds both loopbacks and carries the mark (DESIGN 1479, 1482)")
        elif lit == L2_HOST:
            call = l2_call_of(code, m.start())
            if call:
                add(out, src, "L2", m.start(), "the name localhost given to .%s(...), a fixture's target by host: ::1 comes first, where another listener at that port wins the race; dial the listener's address (tests/net/loopback_target.h), the name by the client's option; a place whose point is the name holds both loopbacks and carries the mark (DESIGN 1479, 1482)" % call)


# Q1: a time cap a test or a benchmark spells as perl's alarm sent to the program (`perl -e 'alarm N; exec @ARGV'
# program`, or that program of perl's as an argument of a list, io::command's `-e`, `alarm N; exec @ARGV`), or as the
# shell's timeout(1)/gtimeout(1), in the string literals of a line, raw ones too (the alarm's text is split over
# several literals around the seconds, "perl -e 'alarm " + n + "; exec @ARGV' "): the literals of one line are read
# together, each on a line of its own, from the text (a literal of the blank code is spaces), so a comment that
# spells the form is none. A program that takes SIGALRM and goes on (a Go program), and the processes a program
# started, outlive such a cap; tests/common/capped_run.h kills the program's process group (DESIGN 1591, 1596)
Q1_PERL = re.compile(r"\bperl\s+-e\b")
Q1_ALARM = re.compile(r"\balarm\b")
Q1_EXEC = re.compile(r"\bexec\b")
Q1_ALARM_EXEC = re.compile(r"\balarm\b.*?;\s*exec\s+@ARGV", re.S)
# timeout at a command's start (a literal's start, after ; | & ( or exec), its options (-s KILL), its span, then the
# literal's end (the command joined at run time) or a word that is no unit of time: "(timeout 5 s)" in a message is
# none
Q1_TIMEOUT = re.compile(r"(?:^|[;|&(]|\bexec)[ \t]*g?timeout[ \t]+(?:-\S+[ \t]+(?:[A-Z]+[ \t]+)?)*\d+(?:\.\d+)?[smhd]?"
                        r"(?:[ \t]*$|[ \t]+(?!(?:s|ms|sec|secs|seconds?|min|minutes?|h|hours?)\b)[\w./'\"$-])", re.M)
RAW_BODY = re.compile(r'R"([^()\\\s"]{0,16})\((.*?)\)\1"', re.S)
Q1_WHAT = ("a time cap by %s: a program that takes SIGALRM and goes on (a Go program) and the processes a program "
           "started outlive it; run it through tests/common/capped_run.h (sgcl_test::run_capped, capped_command, "
           "capped_perl with capped_arguments), which kills the program's process group at the cap (DESIGN 1591, 1596)")


def check_q1(src, out):
    text = src.text
    if "alarm" not in text and "timeout" not in text:
        return
    lines = collections.OrderedDict()   # line -> (the offset of its first literal, its literals, one a line)
    for m in TOKENS.finditer(text):
        lit = m.group(0)
        if lit.startswith('"'):
            body = lit[1:-1 if lit.endswith('"') and len(lit) > 1 else None]
        elif lit.startswith('R"'):
            r = RAW_BODY.match(lit)
            body = r.group(2) if r else lit[2:]
        else:
            continue
        n = src.line_of(m.start())
        first, joined = lines.get(n, (m.start(), None))
        lines[n] = (first, body if joined is None else joined + "\n" + body)
    for n, (pos, joined) in lines.items():
        if Q1_ALARM_EXEC.search(joined) or (Q1_PERL.search(joined) and Q1_ALARM.search(joined) and Q1_EXEC.search(joined)):
            add(out, src, "Q1", pos, Q1_WHAT % "perl's alarm sent to the program")
        elif Q1_TIMEOUT.search(joined):
            add(out, src, "Q1", pos, Q1_WHAT % "the shell's timeout(1), whose signal a program may take and whose "
                                              "children it does not follow")


# the codes of two files, which no per-file check runs: join_facts reports them
JOINED = ("E13", "R2", "I12", "I14")

CHECKS = [("S6", check_s6), ("S7", check_s7), ("E6", check_e6), ("E10", check_e10), ("E11", check_e11), ("E12", check_e12), ("B3", check_b3), ("I4", check_i4),
          ("I6", check_i6), ("I7", check_i7), ("I8", check_i8), ("I9", check_i9), ("I10", check_i10), ("N2", check_n2),
          ("X2", check_x2), ("S8", check_s8), ("P3", check_p3), ("O1", check_o1), ("H2", check_h2),
          ("G5", check_g5), ("I11", check_i11), ("W6", check_w6), ("I13", check_i13), ("L2", check_l2),
          ("Q1", check_q1)]


def codes_for(rel):
    top = rel.split("/", 1)[0]
    return [code for code, (_, dirs) in CODES.items() if top in dirs]


def scan_text(rel, text, codes):
    """The findings of one file: [(code, line, what)] and the marks {line: reason}."""
    src = Source(rel, text)
    out = []
    if rel.endswith(MD_EXT):
        if "E6" in codes:
            check_e6_page(src, out)
        if "S7" in codes:
            check_s7(src, out)
        if "S8" in codes:
            check_s8_page(src, out)
    else:
        for code, f in CHECKS:
            if code in codes:
                f(src, out)
    seen = set()
    findings = []
    for code, line, what, key in out:
        if (code, line) in seen:
            continue
        seen.add((code, line))
        findings.append((code, line, what, key))
    marks = {}
    if MARK in text and not rel.endswith(MD_EXT):   # a page shows the mark; its programs are no place for one
        for n, line in enumerate(text.split("\n"), 1):
            mm = MARK_RE.search(line)
            if mm:
                marks[n] = mm.group(1).strip()
    return findings, marks, src


def mark_for(src, marks, n):
    """The line of the mark covering line n, or None: on the line or on the comment lines directly above it; for the
    name of a class whose head starts on an earlier line (a template<...> line, a head split over lines; H2 and R2
    report at the name), on any line of the head or on the comment lines directly above its first line."""
    first = src.heads.get(n, n)
    for k in range(n, first - 1, -1):
        if k in marks:
            return k
    k = first - 1
    while k > 0 and src.line_text(k).strip().startswith("//"):
        if k in marks:
            return k
        k -= 1
    return None


def scan_file(job):
    """One file's findings, marks and exports, and its facts for the codes of two files. A job (root, rel, codes,
    exports, fact codes): exports asks for the file's exports (N2 runs and the file lies in sgcl/); fact codes the
    facts E13 and R2 join; a job with no codes asks for its exports or facts alone. The result: (rel, rows, marks,
    the mark lines a finding covers, exports, facts); rows None and marks the reason when the file cannot be read."""
    root, rel, codes, want_exports, fact_codes = job
    ROOT[0] = root
    try:
        with open(os.path.join(root, rel), encoding="utf-8", errors="replace") as f:
            # I8 alone reads the leading comment block, its first 40 lines (within 8 KB in every file of the tree today)
            text = f.read(8192) if codes == ("I8",) and not want_exports and not fact_codes else f.read()
    except OSError as e:
        return rel, None, str(e), set(), set(), facts_of(Source(rel, ""), (), {})
    findings, marks, src = scan_text(rel, text, codes)
    exports = exports_of(src) if want_exports else set()
    facts = facts_of(src, fact_codes, marks)
    if not codes:
        return rel, [], {}, set(), exports, facts
    rows = []
    covered = set()
    for code, line, what, key in findings:
        k = mark_for(src, marks, line)
        if k is not None:
            covered.add(k)
        rows.append((code, line, what, " ".join(src.line_text(line).split()), k, marks.get(k) if k else None, key))
    return rel, rows, marks, covered, exports, facts


def bad_marks_of(marks, covered):
    out = []
    for k, reason in marks.items():
        if not reason:
            out.append((k, "a lint-rules-grep mark without its reason: `// lint-rules-grep: ok <reason>`"))
        elif k not in covered:
            out.append((k, "a lint-rules-grep mark with no finding on its line or the line below its comment"))
    return out


# ---------------------------------------------------------------- the run

def files_under(root, paths):
    out, missing = [], []
    for p in paths:
        rel = os.path.normpath(p).replace(os.sep, "/")
        full = os.path.join(root, rel)
        if os.path.isfile(full):
            out.append(rel)
        elif os.path.isdir(full):
            for d, dirs, fs in os.walk(full):
                dirs.sort()
                for name in sorted(fs):
                    if name.endswith(CPP_EXT + MD_EXT + I8_ONLY_EXT):
                        out.append(os.path.relpath(os.path.join(d, name), root).replace(os.sep, "/"))
        else:
            missing.append(p)
    return out, missing


def read_baseline(path):
    """The entries: {(code, file, text): count}, and the notes: {(code, file, text): the fourth field of a row}.
    A row may end in a tab and a note (`# DESIGN 963`), which is no part of the entry: --update-baseline carries it
    over to the rows still frozen."""
    entries = collections.Counter()
    notes = {}
    if not os.path.exists(path):
        return entries, notes
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t", 3)
            if len(parts) >= 3:
                key = tuple(parts[:3])
                entries[key] += 1
                if len(parts) == 4:
                    notes[key] = parts[3]
    return entries, notes


def write_baseline(path, keys, notes):
    with open(path, "w", encoding="utf-8") as f:
        f.write("# The findings of tools/lint_rules_grep.py frozen when its codes came (DESIGN 900); those of the codes before\n")
        f.write("# DESIGN 1043 were each read first, the rows with the note of DESIGN 1043 are listed for their modules' fix work.\n")
        f.write("# One line per finding: code, file and the text of its line, white space collapsed, tab-separated;\n")
        f.write("# a row may end in a tab and a note, which --update-baseline keeps (S7: the package respelling the file).\n")
        f.write("# A finding listed here does not fail the lint; a fix leaves its line to --update-baseline.\n")
        for k in sorted(keys.elements()):
            f.write("\t".join(k) + (("\t" + notes[k]) if k in notes else "") + "\n")


def run_jobs(work, jobs):
    if jobs > 1 and len(work) > 64:
        with multiprocessing.get_context("fork").Pool(jobs) as pool:
            return pool.map(scan_file, work, chunksize=64)
    return [scan_file(w) for w in work]


USAGE = "usage: tools/lint_rules_grep.py [--root TREE] [--codes C,...] [--baseline FILE] [--update-baseline] [--baselined] [--no-info] [--list-codes] [-j N] [PATH ...]"


def main(argv):
    root = os.path.dirname(HERE)
    paths, codes, baseline_path = [], None, None
    update = show_baselined = no_info = False
    jobs = min(8, os.cpu_count() or 1)
    i = 0
    while i < len(argv):
        a = argv[i]
        if a in ("--root", "--codes", "--baseline", "-j") and i + 1 < len(argv):
            v = argv[i + 1]
            if a == "--root":
                root = os.path.abspath(v)
            elif a == "--codes":
                codes = [c.strip().upper() for c in v.split(",") if c.strip()]
                bad = [c for c in codes if c not in CODES]
                if bad:
                    print("lint_rules_grep: no such code: %s (--list-codes)" % ", ".join(bad), file=sys.stderr)
                    return 2
            elif a == "--baseline":
                baseline_path = os.path.abspath(v)
            else:
                if not v.isdigit() or int(v) < 1:
                    print(USAGE, file=sys.stderr)
                    return 2
                jobs = int(v)
            i += 2
            continue
        if a == "--update-baseline":
            update = True
        elif a == "--baselined":
            show_baselined = True
        elif a == "--no-info":
            no_info = True
        elif a == "--list-codes":
            for c, (meaning, dirs) in CODES.items():
                print("%-4s %s; reads %s%s" % (c, meaning, ", ".join(d + "/" for d in dirs),
                                               " (information)" if c in INFO else ""))
            return 0
        elif a.startswith("-"):
            print(USAGE, file=sys.stderr)
            return 2
        else:
            paths.append(a)
        i += 1
    whole = not paths and codes is None
    if update and not whole:
        print("lint_rules_grep: --update-baseline needs the whole tree and every code (no PATH, no --codes)", file=sys.stderr)
        return 2
    if not os.path.isdir(os.path.join(root, "sgcl")):
        print("lint_rules_grep: %s has no sgcl/: nothing to read" % root, file=sys.stderr)
        return 2
    started = time.monotonic()
    files, missing = files_under(root, paths or [t for t in TOP if os.path.isdir(os.path.join(root, t))])
    for p in missing:
        print("%s: error: no such file or directory under %s" % (p, root), file=sys.stderr)
    if missing:
        return 2
    selected = codes or list(CODES)
    n2 = "N2" in selected
    joined = tuple(c for c in JOINED if c in selected)
    work = []
    for rel in files:
        cs = [c for c in codes_for(rel) if c in selected]
        if rel.endswith(MD_EXT):
            cs = [c for c in cs if c in ("E6", "S7", "S8")]
        elif rel.endswith(I8_ONLY_EXT):
            cs = [c for c in cs if c == "I8"]
        if cs:
            facts = tuple(c for c in cs if c in joined)
            work.append((root, rel, tuple(c for c in cs if c not in JOINED), n2 and rel.startswith("sgcl/"), facts))
    if not work:
        print("lint_rules_grep: nothing to read: no file of %s under the paths given" % ", ".join(d + "/" for d in TOP), file=sys.stderr)
        return 2
    results = run_jobs(work, jobs)
    given = {w[1] for w in work}
    if n2 and any(row[6] is not None for r in results if r[1] for row in r[1]):
        # N2's exemption is one set, the exports of every header of sgcl/, whatever the run reads: on a run over
        # some files, the files of sgcl/ the paths leave out are read for their exports alone
        rest, _ = files_under(root, ["sgcl"])
        results += run_jobs([(root, rel, (), True, ()) for rel in rest if rel not in given and rel.endswith(CPP_EXT)], jobs)
    if joined and not whole:
        # E13 and R2 join the facts of sgcl/ and src/, I12 those of tests/ too, I14 those of sgcl/: a run over some
        # files reads the others for their facts alone
        rest, _ = files_under(root, ["sgcl", "src"] + (["tests"] if "I12" in joined and os.path.isdir(os.path.join(root, "tests")) else []))
        results += run_jobs([(root, rel, (), False, joined) for rel in rest if rel not in given and rel.endswith(CPP_EXT)], jobs)
    extra = join_facts(results, joined) if joined else {}
    baseline_path = baseline_path or os.path.join(root, BASELINE_NAME)
    frozen, notes = read_baseline(baseline_path)
    remaining = collections.Counter(frozen)
    current = collections.Counter()
    new, baselined, marked, info, bad = [], [], [], [], []
    per_code = collections.Counter()
    exported = set().union(*(r[4] for r in results))
    for rel, rows, marks, covered, _, _ in sorted(results, key=lambda r: r[0]):
        if rows is None:
            print("%s: error: cannot read: %s" % (rel, marks), file=sys.stderr)
            return 2
        if rel not in given:
            continue
        for code, line, what, text, mark_line, reason, key in rows + extra.get(rel, []):
            if key is not None and key in exported:
                continue
            if mark_line is not None:
                covered.add(mark_line)
            per_code[code] += 1
            if reason:
                marked.append((rel, line, code, what))
                continue
            if code in INFO:
                info.append((rel, line, code, what))   # never baselined, never new (DESIGN 1050)
                continue
            key = (code, rel, text)
            current[key] += 1
            if remaining[key] > 0:
                remaining[key] -= 1
                baselined.append((rel, line, code, what))
            else:
                new.append((rel, line, code, what))
        for line, what in bad_marks_of(marks, covered):
            if whole or "no finding" not in what:
                bad.append((rel, line, what))
    elapsed = time.monotonic() - started
    if update:
        write_baseline(baseline_path, current, notes)
        print("lint_rules_grep: baseline written, %d entries (%s)" % (sum(current.values()), os.path.relpath(baseline_path, root)))
        new = []
    for rel, line, code, what in new:
        print("%s:%d: error: lint-rules-grep %s: %s" % (rel, line, code, what))
    for rel, line, what in bad:
        print("%s:%d: error: %s" % (rel, line, what))
    if not no_info:
        for rel, line, code, what in info:
            print("%s:%d: info: lint-rules-grep %s: %s" % (rel, line, code, what))
    if show_baselined:
        for rel, line, code, what in baselined:
            print("%s:%d: baselined: lint-rules-grep %s: %s" % (rel, line, code, what))
    if whole and not update:
        fixed = [(k, v) for k, v in remaining.items() if v > 0]
        for (code, rel, text), v in sorted(fixed):
            print("%s: note: baseline entry of %s matches nothing any more (fixed: run --update-baseline): %s" % (rel, code, text))
    print("lint_rules_grep: %d files in %.2f s, %d new, %d baselined, %d marked, %d information, %d bad marks; per code: %s" % (
        len(work), elapsed, len(new), len(baselined), len(marked), len(info), len(bad),
        " ".join("%s %d" % (c, per_code[c]) for c in CODES if per_code[c]) or "none"))
    return 1 if (new or bad) else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
