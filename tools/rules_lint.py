#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The library's rules lint (.agent/handoff/RULES.md, DESIGN 641), run over every unit of the tree.

The tree is configured in a temporary directory (cmake with the tests and
SGCL_BUILD_SIMULATION on, configure only: nothing of the library is built)
for its compile database; the clang tool tools/rules_lint/rules_lint.cpp,
built by tools/rules_lint/build.sh against Homebrew's LLVM, reads every unit
of the library and every unit of the tests in parallel (the tests instantiate
templates the library itself does not), in both variants of the library. The
findings are normalised (one per code, file and line, the details of every
unit and instantiation gathered, whichever variant gave them) and printed
grouped by code.

The variants (DESIGN 806): a unit whose command defines SGCL_SIMULATION to
anything but 0 (sgcl_sim's, tests_sim's) is a unit of the simulation, every
other one plain; a file compiled in both is two units. A unit of the
simulation whose sources a plain unit compiles too (its twin) is read only
when the files it includes (every branch of #if followed) name the macro on a
line other than a comment, an #error, settings.h's default and range check
and the link marker's name, or include by a macro; the others read the same
text as their twin, are left out, and the twin's findings stand for both. A
finding only one variant gave says so, "(only under SGCL_SIMULATION)", or
"(only without SGCL_SIMULATION)" where a unit that gave it has a twin that
was read; --json lists its variants. A baseline entry is matched by a
finding of either variant, so one only the simulation reaches is neither
reported as fixed nor dropped by --update-baseline.

Gate codes (a new one fails the run):
  C1  a tracked word in a std container or owner (unmanaged memory)          3.1
  C2  a tracked word in static or thread_local storage                       3.1
  C3  a tracked word in memory from new                                      3.1
  C4  a tracked word handed to a std callable owner (std::function,          3.1, 3.10a
      std::thread, std::async, std::bind, std::packaged_task, a std
      container of them)
  C5  a tracked word in an exception object                                  3.1
  C6  a tracked word sharing storage with data (a union, std::variant)       3.1
  B1  a run-time length given to memcpy, memset or memmove                   5 (Bytes)
  B2  a C++ object copied or filled as bytes                                 3.12
  A1  std stable_sort, stable_partition or inplace_merge over tracked        3.11
      elements
  D1  a destructor declared as one that may throw                            3.8
  D2  a throw in a destructor's body outside a try block                     3.8
  S1  a std type in a public signature                                       4 (Types)
  S3  a piece of a string returned as a string                               4 (Text out)
  X1  std::bad_alloc thrown                                                  5 (Exceptions)
  V1  a string_view kept: a field whose type is or holds one, or a view      4 (Text in), 3.5
      captured by a lambda handed to a deferred call
  K1  a secret in a form nobody zeroes: a public field, parameter, result    3.17
      or hook parameter named as a secret (password, token, api_key, ...:
      the vocabulary in the tool's source) whose type is a string, a
      std::string, a string_view (a field or a result), an optional of
      one, a vector of bytes or strings or an array of bytes; a
      string_view parameter is the read form and no finding (DESIGN 761)
  W1  in the tests alone: force_collect() or force_collect(false), which   pitfall 33
      only wakes the collector, followed in the same function (its
      lambdas read with it), before a waited collection, by
      weak_ptr::lock() or expired() or a comparison of a variable named
      as a live count (alive, destroyed, freed, ...: the vocabulary in the
      tool's source): the check runs before any cycle (DESIGN 848)
  D3  in a destructor the collector runs: a tracked_ptr member read other    3.8
      than through if_alive(), a member holding a tracked word copied or
      assigned, erase/pop/splice on a member container (DESIGN 899)
  W2  a blocking call (a wait, a sleep, kevent, poll, a lookup) outside      3.15a
      detail::parked or park_call and what they call
  V2  a span kept: a field whose type is or holds one, or a span captured    4 (Bytes in)
      by a lambda handed to a deferred call
  V3  a string_view, span or raw pointer into managed memory alive across a  3.5, pitfall 22
      co_await in a library coroutine; a view parameter of a public one
  T2  a raw this, view, span or raw pointer captured by a lambda sent to     3.9
      another thread (spawn_blocking, go_blocking, go, spawn, sgcl::thread)
  G2  recursion in encoding, codec, compress, net, txt, office               5 (Small stack)
  I1  an #include of a higher module (RULES 4's order of the modules)        4 (Placement)
  A2  tracked_ptr<T> by value in a public synchronous function, or by        4 (Parameters)
      reference in a public coroutine (a type holding one too)
  E4  a throw, std::rethrow_exception, or a call of a library function     4 (noexcept)
      that may throw, in a noexcept function outside a try (a rethrow in a
      QuietWakes scope is a wake's, never thrown)
  W4  a wake that may start the workers (spawn, go, enqueue, a close, set,   async rule 5,
      send, notify, unlock ... of sgcl::async) in a noexcept function or a   DESIGN 1130
      destructor outside a try and a QuietWakes scope (DESIGN 1130); in a
      constructor, not a wake on a part it makes and has not named before
  F1  in a library coroutine, a local made from an object locked from a     3.5, DESIGN 938
      weak_ptr (a reference, raw pointer, view, iterator, a range-for's
      __range/__begin/__end, a lock guard) that a path from its declaration
      carries to a co_await outside the lock's hold: the frame's word keeps
      the object alive while the coroutine waits for it to die
  V4  a literal 0 or nullptr (NULL) reaching a string_view parameter: an     4 (Literals construct)
      argument of a call, a constructor or an operator, or the parameter's
      default; C++20's string_view takes it and fails at run time; nothing
      in a requires-expression, sizeof, alignof, noexcept(), a decltype or
      a typeid that does not evaluate its operand (DESIGN 962)
  V11 a public constructor of a class template, or a constructor          4 (Text in)
      template, keeping a string by value (V6's walk over each
      instantiation the units make): its form is const string&; V6 reads
      the other constructors, an out-of-line one in src/ included
  R3  the keep of async::detail::add_timer, or a by-value capture of the    3.4
      callable of async::every or time::every, made from the maker's own
      object (this, a weak field's lock(), the handle's word, a record the
      function makes and points at it; a parameter of the class's own type
      decided where a call of the unit passes the object itself), also
      handed to a function whose body gives that parameter to add_timer's
      keep (in the unit, or in another unit of the run: the tool prints
      {"timer_keep":...} for each such function and the driver keeps the
      call's row where a unit printed it); V11 and R3 gate codes since
      DESIGN 1071 point 6 (package 1076), R3 for its decided rows alone:
      an undecided one (a parameter no call of the unit shows) is listed
      as information
Information (listed with --info, never failing):
  P1  a raw pointer or reference field to a managed type                     3.5
  R1  a root field (root_ptr, unique_ptr, box, box_ptr, frame_ptr), also     3.4
      kept by a std container or holder, or in static or thread storage
      (package 1506)
  T1  a lambda capturing this or by reference handed to a deferred call      3.9
  E1  an explicit destructor call                                            3.7
  S2  a const string& parameter of a public function                         4 (Text in)
  U1  a tracked_ptr or weak_ptr made from this or from the address of a      3.3, pitfall 30
      member in a constructor, or a call through the unique_ptr that
      make_tracked returned (or of a method of this in a constructor) whose
      walk through the unit's calls on the object reaches one (decided; a
      body of another unit on the way: undecided; DESIGN 767, 771, 1467)
  H1  a public class that holds a tracked word, is not a one-word handle    3.1, 3.9
      and has a coroutine member (its own or a base's) that writes the
      object anywhere in its body: a task driven by .wait() runs it on a
      worker, which writes into the caller's stack (DESIGN 866, 873)
  M1  a field of a record the library makes with make_tracked whose type    3.2, pitfall 34
      holds a growing std container in plain memory (std::vector,
      std::string, std::unique_ptr<T[]>, the maps and sets, std::deque,
      ...), without `// plain: <reason>` at the member (DESIGN 873); a
      counted member is no row, named as counted in a row's detail
      (package 1401)
  V5  a public const string& (or const std::string&) or string by value     4 (Text in)
      parameter its function only reads: its form is string_view
      (DESIGN 962)
  V6  a public string parameter by value its function keeps (a field, a     4 (Text in)
      container, a capture, a return, a callee keeping it): its form is
      const string& (DESIGN 962, the owner's correction of 2026-11-03)
  V7  a public string_view parameter its function copies into a string     4 (Text in)
      that it keeps (a member, a container, a capture, a return, a callee
      keeping it): its form is const string&
      "Only reads" is the string_view probe's classification decided on the
      syntax tree: the text followed through the body, into the callees
      whose bodies the unit holds (to depth 5; one outside the unit keeps);
      the rules of the walk stand at the code in the tool's source
  V8  a public const vector<T>&, dynamic_array<T>, array<T, N>,          4 (Bytes and elements in)
      inplace_vector<T, N>, slice<T> or slice<const T> parameter (not of
      characters) its function only reads: its form is span<const T>
  V9  the same parameter its function keeps (a member, a container that
      is no local, a return, a lambda kept, a coroutine's frame, a callee
      keeping it), or one the walk cannot decide: its form is the family
      beside the span (DESIGN 887, 1031); the row's answer says "keeps" or
      "undecided" and why. Not listed: the containers' own members, the
      providers (mixin), the operators but () and [], an override, a
      parameter by value, and one whose element holds a tracked word and
      whose function calls capacity(), owner(), a size-changing member or
      another a span lacks. Every unit answers for the bodies it holds (a
      template in each instantiation it makes); one without the body says
      "undecided", which the answer of the unit with the body replaces
  V10 a public const string&, string_view or string_slice parameter whose    4 (Bytes and elements in)
      text its function uses only as bytes (every use ends in a span or
      slice of bytes, as_span(), a byte pointer or a parameter of bytes,
      none in text, none the walk cannot follow): bytes carried in a text
      type, its form span<const byte> (DESIGN 1030, 1031)
  The codes of the escape probe (DESIGN 1039, 1042), each finding with its
  name, kind, answer ("decided" or "undecided") and why; the rules each
  decides and what it cannot see stand at its code in the tool's source:
  K2  in src/, a function with a secret form among its parameters, result 3.17
      or body (secret_bytes, secret_text, secret<N>, a K1-named value of a
      byte or text type) that grows a std::vector or std::string local,
      parameter or member holding the secret's bytes piece by piece
      (push_back, append, +=, resize, insert), in the order of the source,
      or frees a heap state or array made with new or make_unique that took
      them, without zeroing; a call's result carries the bytes only where the
      callee returns a secret form or is a view or a copy (else undecided); a
      local reserved once at its final size, a vector of self-zeroing
      records, are not one
  H3  a public one-word handle a default constructor (or the constructor  4 (Errors, Shape of types)
      it delegates to) leaves empty: an out-of-line method that dereferences
      the state before any test of the word (also through a private method
      or a free helper it hands the word to), or an entry handing the word
      to a static coroutine of the class untested (DESIGN 780, 781)
  K3  a secret part of a public class's state that no close() zeroes,     3.17
      resets or clears (through the unit's calls); a close dropping the
      state whole is one; a class without close() listed apart ("no
      close()")
  K4  a public to_*, export* or *pem method of a class holding a secret    3.17
      that returns it as a string, std::string, vector<byte> (a form K1
      names) or text as secret_bytes
  L1  a public class with a static parse(text, args...) and no explicit   4 (Literals construct)
      constructor from the same text and arguments; a literal constructor
      throwing anything but bad_expected_access; a string_view literal
      constructor without T(std::nullptr_t) = delete (a template counts
      when its constraint names std::nullptr_t); undecided on a store, a
      document or a document's value node
  E5  a call, in a noexcept operator or getter, of a library function     4 (Errors, noexcept)
      that throws a broken precondition's exception, which E4 leaves to
      the caller (or a [[noreturn]] one whose body lies in another unit);
      not a lambda's, not a call whose object the body tested before;
      undecided where only the object's own fields reach the callee
  M2  in a record M1 reads: a fixed-size plain object held by              3.2, pitfall 34
      std::unique_ptr (in a template's instantiation too), and a
      `// plain:` mark naming neither a test nor a measurement
  P2  a type holding raw pointers beside a tracked word (its non-public   3.5
      bases' too), or an iterator, whose destructor does not zero them by
      a volatile store (directly or through a callee handed the field); a
      void* field its destructor does not zero so
  S4  a public function with a text parameter returning pieces of it as   4 (Text out)
      strings in a pair, tuple, optional, vector or array
  The codes of DESIGN 1052, the lint proposals of the fix packages'
  authors (DESIGN 1050 point 5), joined in the same way:
  V12 a public parameter spelled const char* (a pointer to const char as    4 (Text in)
      written): its form is string_view, or const string& where it is
      kept; a deleted function is a refusal and none
  H4  a public one-word handle that no unit of the tests constructs by its  4 (Shape of types), 7
      default constructor and uses (`T x;` whose first use is no
      assignment, `T{}`, `T()`); a class template is one handle
  H5  a public one-word handle naming its word (_handle_word) that no       4 (Shape of types)
      static_assert of the tests asserts sgcl::req::handle of (directly,
      in a conjunction, or through a concept of the tests; a handle
      without the word is lint_rules_grep H2's); H4 and H5 only on a run
      of the whole tree,
      which reads every unit of the tests ({"handle_test":...} lines)
  P4  a reference, raw pointer, iterator or tracked_ptr into a map (m[k],   3.5
      m.find(k), it->second, a range-for's own) used, on a path of the
      control-flow graph, after a call its page says invalidates it: every
      insertion and erasure of a flat map, clear and assignment of every
      map, erase/take/extract of a node map (undecided: the erased
      element's), an insertion, rehash or reserve for an iterator of std's
      unordered maps, a function taking the map by non-const reference
      (undecided); a local made from a node map's end(), never assigned
      nor moved (++, --, std::advance, std::swap, a helper by reference),
      is no erased element's (DESIGN 1467)
  K5  a URL's text (a net::url's to_string() or userinfo, or a text named   4 (Errors)
      as a URL: undecided) in an argument of an error's construction
      (a class or a function whose name ends in error or exception)
      outside net::detail::url_in_message
  S5, R4 and V13 (DESIGN 1076) carry their titles in INFO below; the codes
  of package 1084, joined in the same way:
  X3  in a state of src/ (a class whose name ends in State or Impl): two     6
      written fields (a std::atomic, a counter written by two functions)
      that different functions write, less than config::cache_line_size
      apart; or one beside a field no function writes and one reads
      (undecided; the tool prints {"field_written":...} for every field a
      unit writes and the driver drops the row where another unit writes
      the field read)
  G3  an accept loop of src/net that starts a task per accepted connection  5 (The group rules)
      with no admission check (a count's load or fetch_add compared, a cap
      of connections, sessions, channels or clients by its name, an enter,
      try_enter, try_acquire or admit) before the start, nor in the started task before
      its first read; the kind says whether the started task checks a count
      after a read (DESIGN 1467)
  G4  a PlaceTable<ip_address> entry whose key is an address not passed     5 (The group rules)
      through unmap() (followed through locals and the unit's calls); a
      parameter no call of its unit gives is undecided, and dropped where
      another unit prints {"key_given":...} for it
  the code of package 1121, information:
  W3  in the tests alone: a void function not forced inline                7 (Counting objects)
      (SGCL_ALWAYS_INLINE) that clears the stack or makes a waited
      collection and counts nothing after, called by a function that then
      counts (a counter, a weak pointer, a query in a function of its own
      frame) before it settles again (its own clearing or collection, or a
      query of the collector called directly or forced inline): its frame keeps
      the stale words of the caller's dead frames through the collections
      (DESIGN 1115, 1121); the detail says what the helper does and what is
      counted
  W5  a wake of W4's list in a loop of a function that is no coroutine:    DESIGN 1119, 1130
      a throw at one wake leaves the others unwoken (DESIGN 1130)
  The code of package 1135, joined in the same way:
  T3  an element of an array or container member of a record R (x.slots[i], 3.14
      p->cells[i]; a member of an element, q.cells[h].value; an element
      of an element; through a local reference bound to it; in a lambda's
      body too) holding a tracked word, copied, assigned from or
      dereferenced before a compare-exchange on a member of the same R
      object (or on an atomic_ref made of one) that a path of the function
      reaches: the copy is made
      before the claim that would make the reader the word's only user;
      decided where the function reaches a second object of R (a thief's
      own ring beside the victim's), undecided where it reaches that one
      alone (an owner's pop of its own ring)
  The code of package 1234, information:
  W6  a thread's waiting form called in a coroutine's body (a coroutine      async rule 1
      lambda's included; a lambda that is no coroutine is code of its own):
      the wait() of an async type a task awaits itself (an operation, a
      task, a promise, an event, a group, a blocking job, a select without
      otherwise, a sleep, a retry, a flight), a condition variable's wait
      over a lock, lock() or lock_shared() of async's mutex and
      shared_mutex (also through a std guard made over one), a range-for
      over an async type, a method x of a library class that has async_x;
      read in sgcl/, src/ and tests/ (DESIGN 1234)
  G6  a store of a state that a peer's requests or input may fill: a       5 (The group rules),
      container field of a record of net, encoding, codec, compress, txt,  13 point 6
      office or io (not a buffer of bytes or characters, not of a fixed
      capacity) that a body other than a constructor or a destructor
      grows, kept where a record of its chain of members is managed or a
      managed type holds it ({"store_held": ...}); its module's table of
      peer stores holds its row (tests/tools/peer_stores_test.py;
      package 1270)
  The code of package 1391, joined in the same way:
  T4  a store, an exchange or a compare-exchange (its success order) of a  3.14, the pages of
      tracked word (sgcl::atomic or atomic_ref of a tracked_ptr or of a     atomic, atomic_ref
      handle) with a constant order weaker than release, the value not
      null, after which a path of the function reaches its end with no
      release fence and no acq_rel or seq_cst read-modify-write: decided
      where that path calls no function the tool does not read, undecided
      where every such path does or leaves through a call that may throw;
      a temporary stored value is a kind of its own (DESIGN 1377, 1390,
      1409)
  The codes of package 1401, joined in the same way:
  M3  a variable holding a counted member (CountedVector, CountedString,  3.6 e, DESIGN 1397,
      CountedPtr, CountedArray, a class marked `// counted:`) in static or  1399
      thread_local storage, or the local of a function that is no
      coroutine (undecided where it is handed on, none where returned)
  M4  a local (or a by-value parameter) of a library coroutine that        DESIGN 1397, 1399
      allocates through the ordinary allocator, alive across a co_await
      or co_yield of its scope (none of a type a template parameter makes)
  M5  a field of a library container or block over a managed array, no    3.6 e, DESIGN 1394,
      tracked word in its elements, grown outside a constructor, held by  1399
      a record made with make_tracked, never handed out as a slice, no
      public class's (decided where it is also shrunk or cleared)
  T5  in the engine's units, the collector's access the thread sanitizer   DESIGN 1381
      sees to a pointer word or weak cell of a record reached from a
      page's slot, with no SGCL_TSAN_ACQUIRE of it in the text before
  The code of package 1437, joined in the same way:
  W7  a guard on a mutex that is a member of a record held across a call  package 1433's two
      that reaches a take of the same member (the member's declaration,   self-deadlocks of ssh
      not the object), followed through the unit's calls and across
      units by every unit's summary of the definitions others call
      ({"w7_fn": ...}), or a second guard on it in the body
  The codes of package 1506 (DESIGN 1333 point 1), information:
  W8  a managed allocation (make_tracked, the maker's forms, a root_ptr   3.8, DESIGN 684, 1268
      made, copied or moved) under a hold of W7's form whose member a
      destructor of D3's set takes (decided where the destructor lies in
      the unit; else kept where a unit of the run printed the member as
      {"sweep_lock": ...})
  G7  in net, encoding, codec, compress, txt, office and io: a sum or a    5 (The group rules),
      product of sizes with an operand from input (bytes of a buffer, a    DESIGN 1267
      reader of integers, a local made of either) compared after the
      arithmetic where it may wrap, the operand not compared alone before
  S9  a public declaration whose parameter or result is a descriptor, a    4 (Types), DESIGN 1268
      numeric user or group id or a signal number as a bare integer (by
      its name, or by a call of the system it reaches as such)
  W9  in a coroutine, a std guard or lock() of a thread lock (no lock of   3.10
      sgcl::async) whose hold spans a co_await or co_yield
  P5  a text parameter of a public function whose text reaches a call of   5 (Checks)
      the system taking a path or a name with no nul_inside on the way
  The code of package 1517, information, as the escape codes:
  P6  a place inside the program's value (a pointer to void a table's      3.5, DESIGN 1502, 1514
      place operation found in a container, a parameter a call of the
      unit gives one, a frame's field, a count read before) used after a
      call that runs the program's code (a table's operation but the
      observers, a callable, a virtual, the program's function, a call of
      the unit that makes one), with no re-find, check or held form
  The code of package 1583, information, as the escape codes:
  K6  a call of a coder that is not crypto's constant-time one            3.17, 6, DESIGN 1484,
      (encoding's base64, base32, hex and their kin, a function of        1579, 1582
      encoding taking a Radix, a function reading an alphabet at an
      index, a wrapper of one, a function named as a coder) whose
      argument carries a secret (K2's carry; a buffer a secret form takes
      later; one the random source fills) or whose value goes into a
      secret form

Where: every code but W1 and W3 in sgcl/ and src/, the placement codes C1-C6, W1,
W3, D3 (DESIGN 950), V4 and W6 in tests/. The exceptions the rules make (bytes.h and bytes.cpp, the engine's
fills and secure_zero for B1; the protocol types of a language or standard,
the in_place tags, from_range_t, std::initializer_list, to_shared's std::shared_ptr,
nullptr_t, the size and integer typedefs, std::byte and the aliases of
a module's aliases.h, sgcl/<module>/aliases.h, for S1) are never reported. Any other deliberate exception is a comment on the
line of the finding, or on a comment line directly above it:

    // rules-lint: ok <reason>

A mark covers every finding on its line. A mark with no reason fails the
run; a mark whose line has no finding fails a run of the whole tree, unless
the line lies in a branch of #if the preprocessor skipped (code of another
platform, whose run checks it): skipped in the units without SGCL_SIMULATION
and, where the units of the simulation skipped anything in its file, in them
too. A mark in a branch of SGCL_SIMULATION of a file in which the units of
the simulation skip nothing else is not checked (the tool does not list the
files a unit reads), and one in a skipped branch of a file only the units of
the simulation read fails as having no finding. tests/fuzz is not read for
marks. The findings that exist
today are frozen in tools/rules_lint_baseline.txt, one line per finding: the
code, the file and the text of the line with its white space collapsed (not
the line number, so edits above it do not move it); a finding the baseline
holds is listed as baselined and does not fail. A gate code's finding that
only a road of package 1459 reaches (a callable handed on, a generic lambda's
instantiation, a pack or a base, what a destructor calls, a noexcept its
written spelling does not say; the tool's "road" field) is listed as `road`:
information until its rows are read, failing nothing, matching no baseline
entry and never written to the baseline (DESIGN 1459); the summary counts
them apart, and --changed prints them as notes with --info alone. With
--without-roads the tool takes the old matchers' steps alone (its --no-roads):
the rows the roads must leave as they were, which the lint's test compares
with a run with them (its case 1a; not beside --memo). A baseline entry that matches
nothing any more is reported as fixed (rewrite the file with
--update-baseline). A row may end in a tab and a note naming its owner
(`# DESIGN <n>: ...`, as in lint_rules_grep's baseline), no part of the
entry, which --update-baseline keeps on one row each (a key standing on
several rows keeps each row's note once); a run of the whole tree prints how
many rows have none (DESIGN 1042).

  tools/rules_lint.py                     the whole tree
  tools/rules_lint.py --units lib         the library's units alone (or tests)
  tools/rules_lint.py --only net/tls      the units whose path holds the text
  tools/rules_lint.py --info              list the information codes too
  tools/rules_lint.py --json FILE         every finding as JSON, with its state
  tools/rules_lint.py --update-baseline   freeze today's gate findings
  tools/rules_lint.py --cdb DIR --all-units   another compile database, every unit in it
  tools/rules_lint.py --changed BASE [--build DIR] [--all-warnings]   the units a change touches
  tools/rules_lint.py --memo DIR [--memo-verify N]   the whole tree, a unit run only when its inputs changed
  tools/rules_lint.py --without-roads     the old matchers' steps alone, without package 1459's roads

--memo DIR (DESIGN 1341) keeps every unit's output in DIR under a key of
everything the unit's run reads (tools/unit_memo.py: the tool's binary, the
unit's command, the SDK and the compiler, every file its #include lines can
reach with the hash of its content), runs only the units whose key holds no
output and hands the driver the stored output of every other unit, so the
join, the baseline and the marks read every unit and the run's result is the
one a run without the memo gives (what the change since a commit cannot
give: R3's rows joined across units, a mark left without its finding). The
compile database is configured afresh in DIR/cdb on every run, so that its
paths stay. A unit that includes by a macro or embeds a file is run every
time. --memo-verify N runs N units the memo answered again; an output that
differs drops the memo and exits 2. The last line before the summary counts
the hits, the misses and the time of the keys, of the parse and of the join.

--changed BASE (DESIGN 746) reads only the units a change since the commit
BASE touches: every unit whose source changed (git diff --name-only BASE,
which covers the uncommitted changes, and the untracked files) and every unit
that includes a changed header. The second set comes from the dependency
information the build directory DIR keeps (the newest build-* directory of
the tree when none is given): the unit's <object>.d (Unix Makefiles), else
the build's .ninja_deps (Ninja); a unit of the simulation the build never
compiled is chosen by the files its #include lines reach (every branch of #if
followed, in every directory that holds the name, the -isystem directories
left out), and its twin's dependency information too; one whose walk meets an
#include by a macro takes its twin's, and is chosen by module when it has no
twin or a changed header no unit of the build names belongs to its module.
Any other unit the build has no dependency information for (every other unit
when the build has none) is chosen by module: every unit of the modules that own the changed headers (the top directory
under sgcl/ and src/, tests/<dir> for a header of the tests); the output says
so. A changed file that is deleted, or a source (.cpp, .cc, .cxx) of no unit
of the compile database, selects nothing, and the output says so. Every
finding is printed as a compiler diagnostic, `path:line: error: rules-lint
CODE ...` for a new one and `warning:` for a baselined or marked one, a
warning only when its file is one the change touched (--all-warnings prints
every one); then the summary, which counts the warnings printed and those
withheld. --changed never writes the baseline and does not check
what only the whole tree can tell (a mark with no finding, a baseline entry
that matches nothing, P1's managed types of other units). The CMake target
rules_lint_changed runs it against `git merge-base HEAD conservative-stack`.

A coroutine whose body clang builds no control-flow graph of is read by V3
in the order of the source, which may miss a path; every unit that read one
so is listed after the findings, `fallback: <unit> <coroutine> (<file>:<line>,
V3 in the order of the source)`, and counted on the summary line (`N
fallback`); the plugin warns of it at the coroutine (DESIGN 918).

--plugin-path builds the same lint as a compiler plugin (DESIGN 751:
tools/rules_lint/build.sh --plugin, the shared library the agent-* presets
load into every compile of the library and the tests with -fplugin=, through
the CMake option SGCL_RULES_LINT_PLUGIN) and prints its path; nothing else is
run. The plugin gives a new gate finding as an error of the compile and a
baselined or marked one as a warning, from the same baseline and marks
(DESIGN 1285: the plugin reads the baseline itself in every compile).

Exit status: 0 clean, 1 a new gate finding or a bad mark, 2 a unit the tool
could not read (or the configure failed, or a bad argument), 77 no LLVM to
build the tool with. The build runs it only through the target
rules_lint_changed, never in ALL.
"""

import argparse
import array
import collections
import concurrent.futures
import json
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True   # no tools/__pycache__ left in the tree by a run of the gate
import unit_memo  # noqa: E402  (the walk of the #include lines and the memo of a unit's output, DESIGN 1341)

GATE = {
    'C1': 'a tracked word in a std container or owner (unmanaged memory)',
    'C2': 'a tracked word in static or thread_local storage',
    'C3': 'a tracked word in memory from new',
    'C4': 'a tracked word handed to a std callable owner',
    'C5': 'a tracked word in an exception object',
    'C6': 'a tracked word sharing storage with data (union, std::variant)',
    'B1': 'a run-time length given to memcpy, memset or memmove',
    'B2': 'a C++ object copied or filled as bytes',
    'A1': 'a std algorithm with a buffer over tracked elements',
    'D1': 'a destructor that may throw',
    'D2': 'a throw in a destructor',
    'S1': 'a std type in a public signature',
    'S3': 'a piece of a string returned as a copy',
    'X1': 'std::bad_alloc thrown',
    'V1': 'a string_view kept (a field, a capture of a deferred call)',
    'K1': 'a secret in a form nobody zeroes',
    'W1': 'a check of what a collection freed, after one not waited for',
    'D3': 'a destructor the collector runs reading, copying or erasing a member',
    'W2': 'a blocking call outside parked or park_call',
    'V2': 'a span kept (a field, a capture of a deferred call)',
    'V3': 'a view or a raw pointer alive across a co_await',
    'T2': 'a raw this, view or pointer in a job sent to another thread',
    'G2': 'a recursion in a parser, decoder or writer',
    'I1': 'a lower module including a higher one',
    'A2': 'a tracked_ptr parameter in the wrong form',
    'E4': 'a throw in a noexcept function',
    'F1': 'a word into an object locked from a weak_ptr, in the frame across a co_await',
    'V4': 'a literal 0 or nullptr given to a string_view parameter',
    # two codes of DESIGN 1052 made gate codes by the owner's word (DESIGN 1071 point 6, package 1076)
    'V11': 'a string by value kept by a constructor of a template (its form const string&)',
    'R3': 'a timer or a ticker that keeps the object that made it',
    # package 1130 (DESIGN 1130): a gate code by the coordinator's prompt
    'W4': 'a wake that may start the workers in a noexcept function or a destructor',
}
INFO = {
    'P1': 'a raw pointer or reference field to a managed type',
    'R1': 'a root field',
    'T1': 'a raw capture handed to a deferred call',
    'E1': 'an explicit destructor call',
    'S2': 'a const string& parameter',
    'U1': 'a tracked_ptr to an object still in its unique_ptr',
    'H1': 'a value type whose coroutine writes it (not a one-word handle)',
    'M1': 'a plain member that grows in a managed object',
    'V5': 'a text parameter only read (its form string_view)',
    'V6': 'a string by value kept (its form const string&)',
    'V7': 'a string_view parameter kept as a string (its form const string&)',
    'V8': 'an elements parameter of one container type only read (its form span<const T>)',
    'V9': 'an elements parameter of one container type kept or undecided (its form the family and the span)',
    'V10': 'bytes carried in a text parameter (its form span<const byte>)',
    # the codes of the escape probe (DESIGN 1039, 1042): information, each finding with its named values
    'K2': 'a secret\'s bytes in a block freed or grown unzeroed (src/)',
    'H3': 'an empty handle\'s state dereferenced before a test',
    'K3': 'a secret its holder keeps past close()',
    'K4': 'a secret handed out by a conversion in a form nobody zeroes',
    'L1': 'a parse without its literal constructor, or a literal constructor of the wrong form',
    'E5': 'a broken precondition\'s throw reached from a noexcept operator or getter',
    'M2': 'a fixed-size plain member of a managed object, or a plain mark naming no measurement',
    'P2': 'raw addresses not zeroed by the destructor, or a void* field',
    'S4': 'pieces of a text returned as strings in a pair, tuple, optional or vector',
    # the lint proposals of the fix packages' authors (DESIGN 1050 point 5, 1052): information, as the escape codes
    'V12': 'a text parameter spelled const char* (its form string_view or const string&)',
    'H4': 'a public handle no test constructs empty',
    'H5': 'a public handle without a static_assert of req::handle in the tests',
    'P4': 'a reference, pointer or iterator into a map used after a call that may invalidate it',
    'K5': 'a URL\'s text in an error message outside url_in_message',
    # the codes of DESIGN 1076: information, as the escape codes
    'S5': 'a slice of a container member whose elements die with their owner',
    'R4': 'a local made by an opening call with no close() on some path out',
    'V13': 'a family and span pair without the form taking an expected of a member',
    # the codes of package 1084: information, as the escape codes
    'X3': 'written fields of a state on one cache line, or one beside a field read',
    'G3': 'an accept loop starting a task per connection with no admission check before the start',
    'G4': 'a place table of addresses keyed by an address not passed through unmap()',
    # the code of package 1121: information
    'W3': 'a test\'s settle helper in a frame of its own, for a caller that counts',
    # package 1130 (DESIGN 1130): information
    'W5': 'a wake in a loop, which a throw at one wake leaves unfinished',
    # the code of package 1135: information, as the escape codes
    'T3': 'a copy of a shared tracked word made before the compare-exchange that claims it',
    # the code of package 1149: information, as the escape codes
    'E7': 'a throw in a noexcept function past handlers of another type, or from a function of another unit',
    # the code of package 1234: information
    'W6': 'a thread\'s waiting form called in a coroutine',
    # the code of package 1270: information, as the escape codes
    'G6': 'a store of a state that a peer\'s requests or input may fill (its bound and share in the module\'s table)',
    # the code of package 1391: information, as the escape codes
    'T4': 'a store of a tracked word weaker than release that nothing ordered follows',
    # the codes of package 1401: information, as the escape codes
    'M3': 'a counted type in static or thread_local storage, or the local of a call that never suspends',
    'M4': 'a coroutine\'s local in plain memory of the ordinary allocator across a suspension',
    'M5': 'a managed array without tracked words that one holder grows',
    'T5': 'a collector\'s access a sanitizer sees to a record a mutator constructs, with no acquire before it',
    # the code of package 1437: information, as the escape codes
    'W7': 'a guard on a mutex member held across a call that takes the same member again',
    # the codes of package 1506 (DESIGN 1333 point 1): information
    'W8': 'a managed allocation under a lock a destructor the collector runs takes',
    'G7': 'a size from input in a sum or a product compared after the arithmetic',
    'S9': 'a descriptor, a user or group id or a signal number as a bare integer in a public declaration',
    'W9': 'a thread lock held across a co_await or co_yield in a coroutine',
    'P5': 'a text parameter reaching the system as a path or a name with no NUL test',
    # the code of package 1517: information, as the escape codes
    'P6': 'a place inside the program\'s value kept across a call that runs the program\'s code',
    # the code of package 1583: information, as the escape codes
    'K6': 'a secret coded as text by a coder that is not constant-time',
}
# V8, V9: the named values each finding carries (DESIGN 1031), kept in the JSON rows
PARAM_CODES = ('V8', 'V9')
PARAM_FIELDS = ('function', 'param', 'type', 'answer', 'form', 'why', 'weak', 'needs')
# the codes of DESIGN 1042 (and of later packages that join them, DESIGN 1052): each finding carries its name (the
# qualified name of the function or class), its kind (the form of its code), its answer ("decided", or "undecided"
# where the syntax tree cannot tell) and why; the JSON rows keep them, every unit's under 'items'
NAMED_CODES = ('K2', 'H3', 'K3', 'K4', 'L1', 'E5', 'M2', 'P2', 'S4', 'V11', 'V12', 'H4', 'H5', 'P4', 'R3', 'K5', 'S5',
               'R4', 'V13', 'X3', 'G3', 'G4', 'T3', 'E7', 'G6', 'T4', 'M3', 'M4', 'M5', 'T5', 'W7',
               'U1',  # U1 since package 1467: decided per called method, undecided where a body lies in another unit
               'W8',  # W8 (package 1506): the unit's swept destructor, or another unit's by its {"sweep_lock"}
               'P6',  # P6 (package 1517): a place kept across the program's code
               'K6')  # K6 (package 1583): a secret coded by a coder that is not constant-time
# H4 and H5 (DESIGN 1052): what the tests hold of a public handle, decided over the whole tree: the tool lists every
# public handle a unit defines (the row's field 'handle') and prints {"handle_test": ..., "form": "empty"|"assert"}
# for a construction or an assertion a unit of the tests holds; a run over a part of the tree gives neither
HANDLE_CODES = {'H4': 'empty', 'H5': 'assert'}
# the kinds a unit gives for a body it does not hold, which yield to a unit's that holds it (DESIGN 1052)
UNSEEN_KINDS = {'a handle whose default constructor lies in another unit'}
NAMED_FIELDS = ('name', 'kind', 'answer', 'why', 'via', 'waits')  # waits: U1's and G3's body of another unit (1481)
ORDER = list(GATE) + list(INFO)

MARK = re.compile(r'//\s*rules-lint:\s*ok\b(.*)$')
MARK_DIRS = ('sgcl/', 'src/', 'tests/')
SOURCE_SUFFIXES = ('.h', '.hpp', '.cpp', '.cc', '.inc', '.ipp', '.cxx', '.hxx')
UNIT_SUFFIXES = ('.cpp', '.cc', '.cxx')  # a file of these is a unit's source, never a header
# the fixtures of the lint's own test: a tree of their own, read only when it is the root
FIXTURES = os.path.join(TREE, 'tests', 'tools', 'rules_lint', 'fixtures')
BASELINE = os.path.join(HERE, 'rules_lint_baseline.txt')


def collapse(text):
    return ' '.join(text.split())


class Sources:
    """The lines of the files of the tree, read once."""

    def __init__(self, root):
        self.root = root
        self.files = {}

    def lines(self, rel):
        if rel not in self.files:
            try:
                with open(os.path.join(self.root, rel), encoding='utf-8', errors='replace') as f:
                    self.files[rel] = f.read().split('\n')
            except OSError:
                self.files[rel] = []
        return self.files[rel]

    def line(self, rel, n):
        lines = self.lines(rel)
        return lines[n - 1] if 0 < n <= len(lines) else ''


# P6 (package 1517) and K6 (package 1583) were added after the tree's marks were written: a mark covers their row
# only where it names the code, `// rules-lint: ok P6: <reason>`; a mark of another code on the line (a recursion's
# G2, a secret's K2) leaves the row listed
NAMED_MARK_CODES = ('P6', 'K6')


def mark_covers(code, reason):
    """Whether a mark with this reason covers a row of code: every code's, but P6's and K6's only when it names the
    code"""
    return code not in NAMED_MARK_CODES or bool(re.match(re.escape(code) + r'\b', reason))


def mark_of(sources, rel, n):
    """The mark covering line n: on the line, or on the comment lines directly above it. (line, reason) or None."""
    m = MARK.search(sources.line(rel, n))
    if m:
        return n, m.group(1).strip()
    k = n - 1
    while k > 0:
        text = sources.line(rel, k).strip()
        if not text.startswith('//'):
            break
        m = MARK.search(text)
        if m:
            return k, m.group(1).strip()
        k -= 1
    return None


def build_tool(plugin=False):
    """The path of the clang tool, or of the compiler plugin, built by tools/rules_lint/build.sh (cached by the hash
    of its source, of build.sh and of the LLVM version); exits 77 without LLVM, 2 when the build fails."""
    script = os.path.join(HERE, 'rules_lint', 'build.sh')
    r = subprocess.run(['sh', script] + (['--plugin'] if plugin else []), capture_output=True, text=True)
    if r.returncode == 77:
        sys.stderr.write(r.stderr)
        sys.exit(77)
    if r.returncode != 0:
        sys.stderr.write(r.stdout + r.stderr)
        sys.stderr.write('rules_lint: the %s did not build\n' % ('plugin' if plugin else 'tool'))
        sys.exit(2)
    return r.stdout.strip().split('\n')[-1]


def llvm_prefix():
    return os.environ.get('LLVM', '/opt/homebrew/opt/llvm')


def tool_args():
    """The arguments that make the LLVM's own headers and the SDK the unit's (the database names Apple's clang)."""
    args = ['-Wno-everything']
    clang = os.path.join(llvm_prefix(), 'bin', 'clang')
    r = subprocess.run([clang, '-print-resource-dir'], capture_output=True, text=True)
    if r.returncode == 0 and r.stdout.strip():
        args.append('-resource-dir=' + r.stdout.strip())
    if shutil.which('xcrun'):
        r = subprocess.run(['xcrun', '--show-sdk-path'], capture_output=True, text=True)
        if r.returncode == 0 and r.stdout.strip():
            args.append('-isysroot' + r.stdout.strip())
    return args


def configure(root, build, fresh=False):
    # SGCL_BUILD_SIMULATION: the units of sgcl_sim and of its tests, the code under SGCL_SIMULATION (DESIGN 806);
    # the Makefile generator whatever CMAKE_GENERATOR says, since generate() reads its build.make (DESIGN 1285);
    # fresh: a directory kept between runs (--memo) configured as a new one would be
    cmd = ['cmake'] + (['--fresh'] if fresh else []) + ['-G', 'Unix Makefiles', '-S', root, '-B', build,
           '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON', '-DCMAKE_BUILD_TYPE=Release',
           '-DSGCL_BUILD_TESTS=ON', '-DSGCL_BUILD_BENCHMARKS=OFF', '-DSGCL_BUILD_EXAMPLES=OFF',
           '-DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON', '-DSGCL_BUILD_SIMULATION=ON']
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write(r.stdout[-4000:] + r.stderr[-4000:])
        sys.stderr.write('rules_lint: cmake could not configure %s\n' % root)
        sys.exit(2)
    generate(root, build)
    return os.path.join(build, 'compile_commands.json')


def generate(root, build):
    """The headers the build makes by a cmake script of the tree before it compiles (sgcl_embed_files' tables, which
    tests/io includes): the build's own commands, run without the build. Nothing is compiled."""
    tools = os.path.join(root, 'tools') + '/'
    for d, _, files in os.walk(build):
        if 'build.make' not in files:
            continue
        with open(os.path.join(d, 'build.make'), errors='replace') as f:
            for line in f:
                m = re.match(r'\tcd (\S+) && (\S*cmake) ((?:-D\S+ )+)-P (\S+)$', line.rstrip('\n'))
                if not m or not m.group(4).startswith(tools):
                    continue
                cmd = [m.group(2)] + m.group(3).split() + ['-P', m.group(4)]
                r = subprocess.run(cmd, cwd=m.group(1), capture_output=True, text=True)
                if r.returncode != 0:
                    sys.stderr.write(r.stdout + r.stderr)
                    sys.stderr.write('rules_lint: a generated header failed: %s\n' % ' '.join(cmd))
                    sys.exit(2)


SIM = 'sim'      # the variant of a unit compiled with SGCL_SIMULATION=1 (DESIGN 609, 806)
PLAIN = 'plain'  # every other unit
VARIANT_TEXT = {SIM: 'only under SGCL_SIMULATION', PLAIN: 'only without SGCL_SIMULATION'}
SIM_DEFINE = re.compile(r'^-DSGCL_SIMULATION(?:=(.*))?$')
# A line that names SGCL_SIMULATION and changes nothing the tool reads when the macro changes: a comment, an
# #error (its condition is a line of its own), the default and the range check of sgcl/core/detail/settings.h, the
# name of the link-time marker (an identifier of a declaration). A file whose every mention is one of these reads
# the same in both variants.
SIM_NEUTRAL = re.compile(r'^\s*(?://.*|#\s*error\b.*|#\s*ifndef\s+SGCL_SIMULATION\s*|'
                         r'#\s*define\s+SGCL_SIMULATION\s+0\s*|'
                         r'#\s*if\s+SGCL_SIMULATION\s*!=\s*0\s*&&\s*SGCL_SIMULATION\s*!=\s*1\s*|'
                         r'SGCL_ABI_SYMBOL_\(.*)$')


def command_args(entry):
    """The arguments of a compile database entry as the compiler gets them: "arguments" as given, "command" read as
    a shell reads it (CMake writes -DSGCL_TEST_MODULE_HEADER=\"<sgcl/core.h>\" in the shell's quotes)."""
    return entry['arguments'] if 'arguments' in entry else shlex.split(entry.get('command', ''))


def variant_of(entry):
    """SIM when the command defines SGCL_SIMULATION to anything but 0 (-DSGCL_SIMULATION, -D SGCL_SIMULATION=1),
    PLAIN otherwise."""
    args = command_args(entry)
    for i, a in enumerate(args):
        if a == '-D' and i + 1 < len(args):
            a = '-D' + args[i + 1]
        m = SIM_DEFINE.match(a)
        if m:
            return PLAIN if (m.group(1) or '1').strip() == '0' else SIM
    return PLAIN


def include_dirs(entry, system=True):
    """The directories the unit's command searches for an #include, in their order; without -isystem when system
    is False."""
    args, dirs = command_args(entry), []
    for i, a in enumerate(args):
        for flag in ('-I', '-isystem', '-iquote') if system else ('-I', '-iquote'):
            if a == flag and i + 1 < len(args):
                dirs.append(args[i + 1])
            elif a.startswith(flag) and len(a) > len(flag):
                dirs.append(a[len(flag):])
    return [os.path.normpath(os.path.join(entry['directory'], d)) for d in dirs]


class MacroReach:
    """Whether a unit reads a file whose text depends on SGCL_SIMULATION: a file of the tree that names it on a line
    SIM_NEUTRAL does not cover, reached by the unit's #include lines (every branch of #if followed, so a unit is
    over-counted, never missed). The macro comes only from the command line, so a unit that reads no such file
    reads the same text in both variants and gives the same findings. A computed #include (a macro naming the
    file) counts as reaching it."""

    def __init__(self, root):
        self.root = root.rstrip('/') + '/'
        self.files = {}  # path -> (names the macro, [(quoted, name)], computed include)
        self.walk = unit_memo.IncludeWalk()  # the one walker of the tree's #include lines (DESIGN 1341)

    def scan(self, path):
        if path not in self.files:
            try:
                with open(path, encoding='utf-8', errors='replace') as f:
                    text = f.read()
            except OSError:
                text = ''
            names = 'SGCL_SIMULATION' in text and any(
                'SGCL_SIMULATION' in line and not SIM_NEUTRAL.match(line) for line in text.split('\n'))
            includes, computed = unit_memo.parse_includes(text)
            self.files[path] = (names, includes, computed)
        return self.files[path]

    def reaches(self, path, dirs):
        seen, stack = {path}, [path]
        while stack:
            p = stack.pop()
            names, includes, computed = self.scan(p)
            if names or computed:
                return True
            for quoted, name in includes:
                for d in ([os.path.dirname(p)] if quoted else []) + dirs:
                    q = os.path.normpath(os.path.join(d, name))
                    if os.path.isfile(q):
                        if q.startswith(self.root) and q not in seen:
                            seen.add(q)
                            stack.append(q)
                        break
        return False

    def closure(self, path, dirs):
        """Every file a unit may read through its #include lines: every branch of #if followed, every directory
        that holds the name taken (not only the first the compiler would take), files outside the tree too (a
        header the build generates includes the tree's), the directories of -isystem left out. (the files, whether
        an #include by a macro was met, which no walk resolves)"""
        seen, clear = self.walk.closure(path, dirs)
        return seen | {path}, not clear


def select_units(db, root, units, all_units, tree):
    """The library's units (the targets sgcl and sgcl_sim: their unity units and the files outside a group) and the
    tests' (one command per file and variant; the other variants of the library the tests build are left out).
    Every entry with all_units. Each unit is keyed (path, variant). A unit of the SGCL_SIMULATION variant whose
    sources a unit of the other variant compiles too (its twin) is read only when it reaches a file that names the
    macro (MacroReach); the others give what their twin gives. (chosen, {plain unit: its twin of SGCL_SIMULATION},
    the twins left out, the simulation's note or None)"""
    chosen = collections.OrderedDict()
    root_slash = root.rstrip('/') + '/'
    for e in db:
        f = os.path.normpath(os.path.join(e['directory'], e['file']))
        out = e.get('output', '')
        if all_units:
            kind = 'unit'
        elif out.startswith(('CMakeFiles/sgcl.dir/', 'CMakeFiles/sgcl_sim.dir/')):
            kind = 'lib'
        elif f.startswith(root_slash + 'tests/') and '/compile_fail/' not in f:
            kind = 'tests'
        else:
            continue
        if units != 'all' and kind != units and kind != 'unit':
            continue
        key = (f, variant_of(e))
        if key not in chosen:
            chosen[key] = (kind, e)
    sim = [k for k in chosen if k[1] == SIM]
    if not sim:
        return chosen, {}, set(), None
    twins = {}
    for k in chosen:
        if k[1] == PLAIN:
            twins.setdefault(tuple(sorted(unit_sources(k[0], tree))), k)
    reach = MacroReach(root)
    same, twin = set(), {}
    for k in sim:
        sources = tuple(sorted(unit_sources(k[0], tree)))
        if sources and sources in twins:
            twin[twins[sources]] = k
            if not reach.reaches(k[0], include_dirs(chosen[k][1])):
                same.add(k)
    for k in same:
        del chosen[k]
    note = ('rules_lint: SGCL_SIMULATION: %d units read, %d left out (their twin without it is read and no file '
            'they include names the macro)' % (len(sim) - len(same), len(same)))
    return chosen, twin, same, note


def unit_name(path, variant):
    return path + (' [SGCL_SIMULATION]' if variant == SIM else '')


class UnitMemo:
    """--memo (DESIGN 1341): a unit's output stored under the key of its inputs (tools/unit_memo.py) and handed to
    the driver as a run of the tool would hand it; every unit is looked up, so the join below reads every unit."""

    def __init__(self, directory, tool, root, extra, verify):
        compiler = os.path.realpath(llvm_prefix())
        self.memo = unit_memo.Memo(directory, 'rules_lint', {
            'tool': unit_memo.binary_identity(tool), 'root': root, 'extra': extra,
            'toolchain': unit_memo.toolchain_identity([compiler]), 'output': 'lines sorted'})
        self.walk = unit_memo.IncludeWalk(unit_memo.toolchain_dirs([compiler]))
        self.verify = verify
        self.key_seconds = 0.0
        self.verified, self.differ = 0, []

    def key(self, unit, entry):
        """The unit's key, or None for a unit no walk can follow (a computed include, an #embed)."""
        start = time.time()
        args = command_args(entry)
        files, clear = self.walk.closure(unit[0], unit_memo.search_dirs(args, entry['directory']),
                                         unit_memo.defines(args), unit_memo.forced_includes(args),
                                         entry['directory'])
        key = self.memo.key({'unit': list(unit), 'entry': entry}, files) if clear else None
        self.key_seconds += time.time() - start
        return key


def run_units(tool, root, chosen, jobs, extra, twins=None, memo=None, timing=None, flags=()):
    """Every unit through the tool; each with a compile database of its one command. Each finding carries the
    variants it stands for, its unit's and SIM too for a unit whose twin of SGCL_SIMULATION was left out (twins:
    'mirrored'; the twin gives the same), and whether the other variant read the same sources (a unit of
    SGCL_SIMULATION, or twins: 'paired', a unit whose twin is read too). With a memo (UnitMemo) a unit whose key
    holds an output is not run: its stored output is parsed as the tool's; a unit run is stored when the tool
    ended well; a sample of the hits is run again and compared (memo.differ names a unit whose output differs)."""
    twins = twins or {}
    work = tempfile.mkdtemp(prefix='sgcl-rules-lint-units-')
    findings, managed, failed = [], set(), []
    tested = set()  # H4, H5: (handle, form) of the tests' units; R3: (callee, 'timer_keep') (DESIGN 1076)
    # H4, H5 (package 1084): (handle, form) -> the rows still undecided, each distinct row once
    handles = {}
    exempt = set()  # V8, V9: the parameters a unit with the body leaves out (file, line, function, parameter)
    # E7 (package 1149): link name -> (name, types it throws, its dependencies "callee`caught|...`only|...`name");
    # type -> its bases
    summaries, bases, cut = {}, {}, set()
    # U1 and G3 (package 1481): (code, key) -> what the unit holding a body printed of it (u1_reach, g3_start)
    reaches = {}
    # W7 (package 1437): link name -> (name, {member: (length, path, place)}, {dependency: (length, prefix, name)})
    locks = {}
    # (unit, coroutine, file, line): the coroutines V3 read in the order of the source, clang having built no
    # control-flow graph of their bodies
    fallbacks = set()
    # variant -> file -> {(from, to)}: the lines the preprocessor skipped in a unit of that variant
    skipped = {PLAIN: collections.defaultdict(set), SIM: collections.defaultdict(set)}
    args = ['--extra-arg=' + a for a in extra] + list(flags)  # flags: the tool's own (--no-roads)

    def one(i, key, entry):
        d = os.path.join(work, str(i))
        os.mkdir(d)
        with open(os.path.join(d, 'compile_commands.json'), 'w') as f:
            json.dump([entry], f)
        r = subprocess.run([tool, '-p', d, '--root=' + root] + args + [key[0]], capture_output=True, text=True)
        # the unit's lines in one order: the tool prints some of them in the order of sets of the syntax tree's
        # pointers, which differs from run to run; the parse below reads them in any order but for the join's first
        # answer, so sorted they give the same rows on every run, and one unit's output is a function of its inputs,
        # which the memo needs (DESIGN 1341)
        return key, r.returncode, ''.join(sorted(r.stdout.splitlines(keepends=True))), r.stderr

    results, keys, hits = [], {}, []
    try:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            futures = []
            for i, (k, (kind, e)) in enumerate(chosen.items()):
                key = memo.key(k, e) if memo else None
                stored = memo.memo.get(key) if key else None
                if stored is not None:
                    memo.memo.hits += 1
                    hits.append((i, k, e, stored))
                    results.append((k, stored['code'], stored['out'], ''))
                    continue
                if memo:
                    if key:
                        memo.memo.misses += 1
                        keys[k] = key
                    else:
                        memo.memo.opaque += 1
                futures.append(pool.submit(one, i, k, e))
            for fut in concurrent.futures.as_completed(futures):
                k, code, out, err = fut.result()
                results.append((k, code, out, err))
                if k in keys and code == 0:
                    memo.memo.put(keys[k], {'code': code, 'out': out})
            if memo and memo.verify:
                # the memo's self-test: a sample of the hits run again, the output compared byte for byte
                again = unit_memo.sample(hits, memo.verify)
                runs = [(pool.submit(one, i, k, e), stored) for i, k, e, stored in again]
                for fut, stored in runs:
                    k, code, out, _ = fut.result()
                    memo.verified += 1
                    if code != stored['code'] or out != stored['out']:
                        memo.differ.append(unit_name(*k))
        parse_start = time.time()
        # the outputs read in the order of the units, whichever finished first: a join that keeps the first answer it
        # meets (the reason of a V8-V10 row whose units disagree) then gives the same rows on every run, with the memo
        # or without it (DESIGN 1341)
        order = {k: i for i, k in enumerate(chosen)}
        results.sort(key=lambda r: order[r[0]])
        for (path, variant), code, out, err in results:
            if code != 0:
                failed.append((unit_name(path, variant), code, err.strip().split('\n')[-1] if err.strip() else ''))
            for line in out.split('\n'):
                if not line.startswith('{'):
                    continue
                try:
                    o = json.loads(line)
                except ValueError:
                    continue
                if 'managed' in o:
                    managed.add(o['managed'])
                elif 'skipped' in o:
                    skipped[variant][o['skipped']].add((o['from'], o['to']))
                elif 'fallback' in o:
                    fallbacks.add((unit_name(path, variant), o['fallback'], o['file'], o['line']))
                elif 'exempt' in o:
                    exempt.add((o['file'], o['line'], o.get('function'), o.get('param')))
                elif 'handle_test' in o:
                    tested.add((o['handle_test'], o.get('form')))
                    handles.pop((o['handle_test'], o.get('form')), None)
                elif 'timer_keep' in o:  # R3 (DESIGN 1076): a body giving its parameter to add_timer's keep
                    tested.add((o['timer_keep'], 'timer_keep'))
                elif 'field_written' in o:  # X3 (package 1084): a field of a state some unit writes
                    tested.add((o['field_written'], 'field_written'))
                elif 'key_given' in o:  # G4 (package 1084): a parameter keying a place table a call gives
                    tested.add((o['key_given'], 'key_given'))
                elif 'store_held' in o:  # G6 (package 1270): a record a managed type holds
                    tested.add((o['store_held'], 'store_held'))
                elif 'sweep_lock' in o:  # W8 (package 1506): a member a destructor the collector runs takes
                    tested.add((o['sweep_lock'], 'sweep_lock'))
                    tested.add(((o['sweep_lock'], o.get('by', '')), 'sweep_way'))
                elif 'e7_fn' in o:  # E7 (package 1149): a definition another unit calls without its body
                    name, throws, deps = summaries.setdefault(o['e7_fn'], (o.get('name', ''), set(), set()))
                    throws.update(t for t in o.get('throws', '').split('|') if t)
                    deps.update(d for d in o.get('deps', '').split('\n') if d)
                    if o.get('cut'):  # its set passed a bound in that unit: the summary was cut
                        cut.add(o['e7_fn'])
                elif 'w7_fn' in o:  # W7 (package 1437): a definition another unit calls without its body
                    _, takes, deps = locks.setdefault(o['w7_fn'], (o.get('name', ''), {}, {}))
                    for t in o.get('takes', '').split('\n'):
                        if t:
                            key, length, path, at = (t.split('`') + ['', '', ''])[:4]
                            better_way(takes, key, (int(length or 0), path, at))
                    for d in o.get('deps', '').split('\n'):
                        if d:
                            link, name, length, prefix = (d.split('`') + ['', '', ''])[:4]
                            better_way(deps, link, (int(length or 0), prefix, name))
                elif 'u1_reach' in o or 'g3_start' in o:  # U1, G3 (package 1481): a body's answer for the other units
                    key = ('U1', o['u1_reach']) if 'u1_reach' in o else ('G3', o['g3_start'])
                    old = reaches.get(key)
                    if old is None or REACH_RANK[key[0]].get(o.get('state'), 0) > REACH_RANK[key[0]].get(old.get('state'), 0):
                        reaches[key] = o  # the units (variants) disagreeing: the answer that keeps a row
                elif 'e7_type' in o:  # E7: the bases of a type a unit saw thrown or caught
                    bases.setdefault(o['e7_type'], set()).update(b for b in o.get('bases', '').split('|') if b)
                elif 'code' in o:
                    pairing = twins.get((path, variant))
                    o['variants'] = (PLAIN, SIM) if pairing == 'mirrored' else (variant,)
                    o['paired'] = variant == SIM or pairing == 'paired'
                    if o['code'] in HANDLE_CODES:
                        # H4, H5 (package 1084): a row the tests decide is dropped where its construction or
                        # assertion is seen, not kept to normalise; the units' copies of one row kept once
                        hk = (o.get('handle'), HANDLE_CODES[o['code']])
                        if hk not in tested:
                            handles.setdefault(hk, {}).setdefault(json.dumps(o, sort_keys=True), o)
                        continue
                    findings.append(o)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    for rows in handles.values():
        findings.extend(rows.values())
    findings = join_throws(findings, summaries, bases, cut)
    findings = join_reaches(findings, reaches)
    findings = join_locks(findings, locks)
    findings = resolve_params(findings, exempt)
    if timing is not None:
        timing['parse'] = time.time() - parse_start
    return findings, managed, failed, skipped, fallbacks, tested


# U1 and G3 (package 1481): of two answers a body's units print, the one that keeps a row wins (the plain and the
# simulation's variant of a unit may differ)
REACH_RANK = {'U1': {'none': 0, 'unseen': 1, 'binding': 2}, 'G3': {'clean': 0, 'unseen': 1, 'inside': 2, 'none': 2}}
U1_UNSEEN = ', whose body lies in another unit'
U1_BINDING = ('the call reaches a tracked_ptr or weak_ptr made of the object or a part of it while the object is still '
              'unique (RULES 3.3)')


def join_reaches(findings, reaches):
    """U1 and G3 (package 1481): a row undecided for want of a body another unit holds (its 'waits_link') is decided
    by what that unit printed of the body; the row keeps the name of the body its answer rests on ('waits'). U1: none
    drops the row; binding decides it, the way joined to the row's detail; unseen goes on to the body that unit
    lacks, the row naming it; a key met twice (a cycle across units), a body no unit of the run printed, or a walk
    that passed its depth leaves the row undecided. G3: a check before every read drops the row; a check after a
    read, or none, decides it; a call of a body that unit lacks leaves it undecided."""
    out = []
    for o in findings:
        link = o.get('waits_link')
        if o['code'] not in ('U1', 'G3') or not link or o.get('answer') != 'undecided':
            out.append(o)
            continue
        if o['code'] == 'G3':
            r = reaches.get(('G3', link))
            if r is None or r.get('state') == 'unseen':
                if r is not None:
                    o['why'] = r.get('why', o.get('why'))
                out.append(o)
                continue
            if r.get('state') == 'clean':
                continue
            o['kind'] = 'a check only inside the started task' if r.get('state') == 'inside' else 'no admission check'
            o['answer'] = 'decided'
            o['why'] = r.get('why', o.get('why'))
            out.append(o)
            continue
        tail = o.get('waits', '') + U1_UNSEEN + ' (undecided)'
        if not o['detail'].endswith(tail):
            out.append(o)
            continue
        prefix = o['detail'][:-len(tail)]
        seen, drop = set(), False
        while True:
            r = reaches.get(('U1', link))
            if r is None:
                break  # no unit of the run printed the body: undecided, naming it
            if link in seen:
                o['why'] = 'the walks of the units call one another round in a cycle, and no binding on the way'
                break
            seen.add(link)
            state = r.get('state')
            if state == 'none':
                drop = True
                break
            if state == 'binding':
                o['detail'] = prefix + r.get('where', '')
                o['answer'] = 'decided'
                o['why'] = U1_BINDING + (' (the binding at %s)' % r['at'] if r.get('at') else '')
                break
            nxt, name, where = r.get('next', ''), r.get('next_name', ''), r.get('where', '')
            if not nxt or not where.endswith(name + U1_UNSEEN):
                o['detail'] = prefix + where + ' (undecided)'
                o['why'] = ('the walk of the unit that holds %s passed its depth without a binding: undecided by '
                            'its depth, no function to join' % o.get('waits', ''))
                break
            prefix += where[:-len(name + U1_UNSEEN)]
            o['detail'] = prefix + name + U1_UNSEEN + ' (undecided)'
            o['waits'], o['waits_link'], link = name, nxt, nxt
        if not drop:
            out.append(o)
    return out


def parse_dep(text):
    """An E7 dependency: the link name, what the handlers between catch, the types a `throw;` on the way lets out (an
    exception that reached its handler is of that handler's type), the reader's name, whether its types come as typed
    rethrows (w) and whether it is a pure virtual function (p, package 1506: no row of a body no unit holds)."""
    callee, caught, only, name, flags = (text.split('`') + ['', '', '', ''])[:5]
    return (callee, tuple(c for c in caught.split('|') if c), tuple(c for c in only.split('|') if c), name or callee,
            'w' in flags, 'p' in flags)


# E7 (package 1481): a rethrow of a slot whose captures the tool read lets out "std::rethrow_exception(T)", a typed
# rethrow: a handler of T or of a base takes it, and a QuietWakes scope (its handlers name std::rethrow_exception)
# takes it as every rethrow; "std::rethrow_exception" alone is a rethrow of what nobody read
RETHROW = 'std::rethrow_exception'
# what a callable whose target no unit sees lets out (fix round 1 of package 1481, D1; rules_lint.cpp Opaque): carried
# through the summaries, never a row's type; a rethrow of a slot holding it is any rethrow
OPAQUE = '(what an unseen callable throws)'
# the slots of a function or a task (rules_lint.cpp slotOf): one no unit of the run printed holds any exception
PSEUDO = ('field:', 'param:', 'task:')


def rethrown(t):
    """A type let out by a rethrow (a dependency reached through a slot): its typed form."""
    if t == OPAQUE:
        return RETHROW
    return t if t.startswith(RETHROW) else '%s(%s)' % (RETHROW, t)


def join_throws(findings, summaries, bases, cut=()):
    """E7 (package 1149): what each definition the units summarised throws, through the definitions of other
    units it calls, past the handlers between (a handler takes its type, a base of it, or everything: "..."), until
    nothing grows; then each call a unit could not decide (a row with 'deps') is decided by its dependencies: a type
    left past the handlers makes it "a call of a function of another unit that throws"; else a dependency whose
    summary was cut (cut: its set passed a bound in a unit, or it reaches such a dependency) makes it "a call of a
    function whose summary was cut", undecided, on every run; else a dependency with no summary in the run makes it
    "a call of a function no unit holds the body of", undecided, kept on a run of the whole tree alone (normalise:
    'unseen'); else it is dropped. A cut summary gives no type: what was kept depends on the order its unit filled
    it in, so only whole summaries decide, and the answer is the same whatever the order (fix round 1, D2)."""
    def catches(caught, t):
        typed = t.startswith(RETHROW + '(') and t.endswith(')')
        inner = t[len(RETHROW) + 1:-1] if typed else t
        return any(c == '...' or c == t or c == inner or (typed and c == RETHROW) or c in bases.get(inner, ())
                   for c in caught)

    def left(caught, only, t):
        return not catches(caught, t) and all(catches((o,), t) for o in only)

    deps = {m: [parse_dep(d) for d in v[2]] for m, v in summaries.items()}
    cut = set(cut)
    grew = True
    while grew:  # a summary that reaches a cut one past its handlers is cut too
        grew = False
        for m, ds in deps.items():
            if m not in cut and any(callee in cut and '...' not in caught for callee, caught, _, _, _, _ in ds):
                cut.add(m)
                grew = True
    throws = {m: (set() if m in cut else set(v[1])) for m, v in summaries.items()}

    def given(callee):
        """What a dependency throws; a slot no unit of the run printed (a field no unit writes, a parameter or a
        task whose function no unit summarised) holds any exception (package 1481; fix round 1, D2)."""
        if callee in throws:
            return throws[callee]
        return (RETHROW,) if callee.startswith(PSEUDO) else ()

    grew = True
    while grew:
        grew = False
        for m, ds in deps.items():
            if m in cut:
                continue
            mine = throws[m]
            for callee, caught, only, _, wrap, _ in ds:
                for t in list(given(callee)):
                    t = rethrown(t) if wrap else t
                    if t not in mine and left(caught, only, t):
                        mine.add(t)
                        grew = True
    out = []
    for o in findings:
        if o['code'] != 'E7' or 'deps' not in o:
            out.append(o)
            continue
        past, unseen, cutted = {}, [], []
        for callee, caught, only, name, wrap, pure in (parse_dep(d) for d in o.pop('deps').split('\n') if d):
            if callee in cut and '...' not in caught:
                cutted.append(summaries[callee][0] or name)
                continue
            if callee not in summaries and not callee.startswith(PSEUDO):
                if not pure:  # a pure virtual no unit gives a body of: the unseen target alone (package 1506)
                    unseen.append(name)
                continue
            for t in sorted(rethrown(x) if wrap else x for x in given(callee)):
                if t != OPAQUE and left(caught, only, t):
                    past.setdefault((summaries[callee][0] if callee in summaries else '') or name, []).append(t)
        if past:
            via = '; '.join('%s throws %s' % (n, ', '.join(ts)) for n, ts in sorted(past.items()))
            o['detail'] += ' (another unit: %s)' % via
            o['kind'] = 'a call of a function of another unit that throws'
            o['answer'] = 'decided'
            o['why'] = 'a throw of another unit no handler on the way catches ends the program here'
        elif cutted:
            o['detail'] += ' (the summary of %s was cut at its limits)' % ', '.join(sorted(set(cutted)))
            o['kind'] = 'a call of a function whose summary was cut'
            o['answer'] = 'undecided'
            o['why'] = ('a function on the way throws more than 32 types or reaches more than 64 functions of other '
                        'units: its summary was cut, a throw or none')
        elif unseen:
            o['detail'] += ' (no unit holds the body of %s)' % ', '.join(sorted(set(unseen)))
            o['kind'] = 'a call of a function no unit holds the body of'
            o['answer'] = 'undecided'
            o['why'] = 'not declared noexcept, and no unit of the run holds the body: a throw or none'
            o['unseen'] = True
        else:
            continue
        out.append(o)
    return out


# W7 (package 1437): why a row of it matters, the tool's words (rules_lint.cpp, locksTakenAgain)
LOCK_REASON = ('a thread lock taken twice by one thread waits for ever (a task\'s async lock the same); the key is the '
               'member\'s declaration: two objects of one type taken in a fixed order, or a child under its parent, '
               'carry the mark')


def better_way(ways, key, way):
    """W7 (package 1437): keeps for a key the shorter way, of two of one length the least by its text."""
    old = ways.get(key)
    if old is None or way[:2] < old[:2]:
        ways[key] = way
        return True
    return False


def join_locks(findings, locks):
    """W7 (package 1437): the members each definition the units summarised reaches, through the definitions of other
    units it calls, until nothing grows (each member by its shortest way, then the least by text); then each call a
    unit could not decide (a row with 'w7deps': the functions of other units its callee reaches, each with the way
    to it) is decided by them: a dependency that reaches the member held makes it "a call of a function of another
    unit that takes the member again", with the whole way; else it is dropped. A row of another code passes as it
    is."""
    def joined(prefix, name, rest):
        return ' -> '.join(x for x in (prefix, name, rest) if x)

    reach = {link: dict(v[1]) for link, v in locks.items()}
    grew = True
    while grew:
        grew = False
        for link, (_, _, deps) in locks.items():
            mine = reach[link]
            for dep, (_, prefix, name) in deps.items():
                for key, (_, path, at) in list(reach.get(dep, {}).items()):
                    text = joined(prefix, name, path)
                    if better_way(mine, key, (text.count(' -> ') + 1, text, at)):
                        grew = True
    out = []
    for o in findings:
        if o['code'] != 'W7' or 'w7deps' not in o:
            out.append(o)
            continue
        key = o.pop('w7key', '')
        best = None
        for way in o.pop('w7deps').split('\n'):
            if not way:
                continue
            link, name, prefix = (way.split('`') + ['', ''])[:3]
            got = reach.get(link, {}).get(key)
            if got is None:
                continue
            text = joined(prefix, name, got[1])
            cand = (text.count(' -> '), text, got[2])
            if best is None or cand[:2] < best[:2]:
                best = cand
        if best is None:
            continue
        o['detail'] += ', which takes it again: %s' % best[1]
        o['kind'] = 'a call of a function of another unit that takes the member again'
        o['answer'] = 'decided'
        o['why'] = '%s, taken again at %s; %s' % (o.get('why', ''), best[2], LOCK_REASON)
        out.append(o)
    return out


def resolve_params(findings, exempt):
    """V8 and V9 (DESIGN 1031): one answer per parameter from the answers of every unit. A unit that holds no body of
    the function (its body in another unit, a template it does not instantiate) says "undecided" weakly; the units
    that read a body decide: "keeps" when one keeps (a template's instantiations may differ), else "undecided" when
    one could not decide, else "reads", the finding V8 or V9 by it. A parameter a unit with the body leaves out
    (exempt) gives nothing. V10's answers are resolved the same way, its code kept: a unit that holds the body of a
    callee taking the bytes as a span (the read form) may see it keep them where another unit took the span as read."""
    groups, out = collections.OrderedDict(), []
    for o in findings:
        # V12 (DESIGN 1076): a parameter the unit with the body found no text (a byte buffer) is none
        if o['code'] == 'V12' and (o['file'], o['line'], o.get('name'), o.get('param')) in exempt:
            continue
        if (o['code'] in PARAM_CODES or o['code'] == 'V10') and 'answer' in o:
            family = 'V10' if o['code'] == 'V10' else 'V8|V9'
            groups.setdefault((family, o['file'], o['line'], o.get('function'), o.get('param')), []).append(o)
        else:
            out.append(o)
    for key, items in groups.items():
        if key[0] != 'V10' and key[1:] in exempt:
            continue
        strong = [o for o in items if o.get('weak') != '1'] or items
        for answer in ('keeps', 'undecided', 'reads'):
            pick = sorted((o for o in strong if o['answer'] == answer), key=lambda o: o['detail'])
            if pick:
                break
        best = dict(pick[0])
        best['code'] = 'V10' if key[0] == 'V10' else 'V8' if answer == 'reads' else 'V9'
        best['variants'] = tuple(sorted({v for o in items for v in o.get('variants', (PLAIN,))}))
        best['paired'] = any(o.get('paired') for o in items)
        out.append(best)
    return out


def normalise(findings, managed, tested=None, whole=True):
    """One finding per code, file and line, with the details of every unit and instantiation that gave it and the
    variants of those units, and the findings a unit gave whose sources the other variant read too; P1 only where
    the field's target is a managed type; H4 and H5 only on a run of the whole tree (whole), where the tests hold no
    construction (H4) or assertion (H5) of the handle (tested: (handle, form)). roads: per row, the new roads of
    package 1459 that found it, or None where a finding of an old road stands among its findings."""
    merged, variants, paired, fields, roads = {}, {}, set(), {}, {}
    tested = tested or set()
    sweep_ways = None  # W8: a sweep lock's destructor way by its key, read from tested at the first row that needs it
    for o in findings:
        if o['code'] in HANDLE_CODES and (not whole or (o.get('handle'), HANDLE_CODES[o['code']]) in tested):
            continue
        # E7 (package 1149): a dependency no unit of the run summarised tells something on a run of the whole tree alone
        if o['code'] == 'E7' and o.get('unseen') and not whole:
            continue
        # R3 (DESIGN 1076): a call handing the maker's word to a function of another unit counts where a unit of the
        # run holds that function's body and printed that it gives the parameter to add_timer's keep
        if o['code'] == 'R3' and o.get('via') and (o['via'], 'timer_keep') not in tested:
            continue
        # X3 (package 1084): a field beside a written one that no unit of the run writes (another unit's write drops it)
        if o['code'] == 'X3' and o.get('neighbour') and (o['neighbour'], 'field_written') in tested:
            continue
        # W8 (package 1506): a hold whose member only another unit's swept destructor can take counts where a unit
        # of the run printed it as a sweep lock
        if o['code'] == 'W8' and o.get('sweepkey') and (o['sweepkey'], 'sweep_lock') not in tested:
            continue
        if o['code'] == 'W8' and o.get('sweepkey'):  # the destructor's way that unit printed, the least by name
            if sweep_ways is None:
                sweep_ways = {}
                for k, form in tested or ():
                    if form == 'sweep_way' and k[1] and (k[0] not in sweep_ways or k[1] < sweep_ways[k[0]]):
                        sweep_ways[k[0]] = k[1]
            way = sweep_ways.get(o['sweepkey'])
            tail = ' (a destructor the collector runs in another unit takes it)'
            if way and o['detail'].endswith(tail):
                o['detail'] = o['detail'][:-len(tail)] + ' (a destructor the collector runs takes it: %s)' % way
        # G4 (package 1084): a parameter no call of its unit gives, where another unit of the run holds a call of it
        if o['code'] == 'G4' and o.get('given') and (o['given'], 'key_given') in tested:
            continue
        if o['code'] == 'P1':
            target = o['detail'].rsplit(' -> ', 1)[-1]
            if target not in managed:
                continue
        # G6 (package 1270): a store of a state: a record of the field's chain managed, or held by a managed type
        if o['code'] == 'G6' and not any(t in managed or (t, 'store_held') in tested
                                         for t in o.get('targets', '').split('|') if t):
            continue
        # P2 (DESIGN 1042): raw pointers to records beside a tracked owner count only where a record is managed
        if o['code'] == 'P2' and o.get('targets') and not any(t in managed for t in o['targets'].split('|')):
            continue
        k = (o['code'], o['file'], o['line'])
        merged.setdefault(k, set()).add(o['detail'])
        if o.get('road') and roads.get(k, ()) is not None:
            roads.setdefault(k, set()).add(o['road'])
        else:
            roads[k] = None
        variants.setdefault(k, set()).update(o.get('variants', (PLAIN,)))
        if o.get('paired'):
            paired.add(k)
        if o['code'] in PARAM_CODES or o['code'] == 'V10':
            row = {f: o[f] for f in PARAM_FIELDS if f in o}
            if row not in fields.setdefault(k, []):
                fields[k].append(row)
        elif o['code'] in NAMED_CODES:
            row = {f: o[f] for f in NAMED_FIELDS if f in o}
            if row not in fields.setdefault(k, []):
                fields[k].append(row)
    return merged, variants, paired, fields, roads


def named_answer(items):
    """The answer of a finding of NAMED_CODES from every unit's: "decided" when a unit decided it (the unit that holds
    the body, the definition), else "undecided"."""
    return 'decided' if any(i.get('answer') == 'decided' for i in items) else 'undecided'


def unread_lines(skipped):
    """(lines, files) of sgcl/ and src/ the run did not read: per file the lines its units without SGCL_SIMULATION
    skipped, and of those, where the units of the simulation skipped anything in the file, the lines they skipped
    too (the reading of not_compiled in main)."""
    lines = files = 0
    for rel, ranges in skipped[PLAIN].items():
        if not rel.startswith(('sgcl/', 'src/')):
            continue
        out = set()
        for lo, hi in ranges:
            out.update(range(lo, hi + 1))
        if rel in skipped[SIM]:
            sim = set()
            for lo, hi in skipped[SIM][rel]:
                sim.update(range(lo, hi + 1))
            out &= sim
        if out:
            lines += len(out)
            files += 1
    return lines, files


FIXTURE_EXPECT = re.compile(r'expect:\s*([A-Za-z0-9/, ]+?)(?::|$|\s{2,}|\s*//)')  # tests/tools/rules_lint_test.py's


def fixture_counts(root):
    """{code: the fixture lines that expect it} of the lint's own fixtures (tests/tools/rules_lint/fixtures of the
    tree read, its `// expect: CODE[/state]` lines)."""
    out = collections.Counter()
    top = os.path.join(root, 'tests', 'tools', 'rules_lint', 'fixtures')
    for d, _, names in os.walk(top):
        for name in names:
            if not name.endswith(('.cxx', '.hxx', '.h')):
                continue
            with open(os.path.join(d, name), encoding='utf-8', errors='replace') as f:
                for line in f:
                    m = FIXTURE_EXPECT.search(line)
                    if m:
                        for item in set(i.partition('/')[0] for i in m.group(1).replace(',', ' ').split()):
                            if item != 'none':
                                out[item] += 1
    return out


def read_baseline(path):
    """The entries: {(code, file, text): count}, and the notes: {(code, file, text): [the note of each row, None
    for a row without one]} in the file's order. A row may end in a tab and a note naming its owner (`# DESIGN
    1001: ...`, the spelling of lint_rules_grep's baseline), which is no part of the entry: --update-baseline carries
    each row's note over to a row still frozen, once (DESIGN 1042; a key may stand on several rows)."""
    entries = collections.Counter()
    notes = {}
    if not os.path.exists(path):
        return entries, notes
    with open(path, encoding='utf-8') as f:
        for line in f:
            line = line.rstrip('\n')
            if not line or line.startswith('#'):
                continue
            parts = line.split('\t', 3)
            if len(parts) >= 3:
                key = tuple(parts[:3])
                entries[key] += 1
                notes.setdefault(key, []).append(parts[3] if len(parts) == 4 else None)
    return entries, notes


def unowned(baseline, notes):
    """The baseline's rows without an owner note."""
    return sum(1 for k in baseline for n in notes.get(k, [None] * baseline[k]) if n is None)


def write_baseline(path, keys, notes):
    with open(path, 'w', encoding='utf-8') as f:
        f.write('# The rules lint\'s findings frozen on the day the lint came (tools/rules_lint.py, DESIGN 641).\n')
        f.write('# One line per finding: code, file and the text of its line, white space collapsed, tab-separated;\n')
        f.write('# a row may end in a tab and a note naming its owner, which --update-baseline keeps (DESIGN 1042).\n')
        f.write('# A finding listed here does not fail the lint; a fix leaves its line to --update-baseline.\n')
        for k in sorted(keys):
            # the rows of a key keep their notes, the noted ones first, each written once; a row more than the old
            # baseline held goes without one
            kept = sorted(notes.get(k, []), key=lambda n: n is None)
            for i in range(keys[k]):
                note = kept[i] if i < len(kept) else None
                f.write('\t'.join(k) + (('\t' + note) if note is not None else '') + '\n')


def scan_marks(root):
    """Every mark in the files of the tree that the lint reports on: {(file, line): reason}."""
    marks = {}
    fixtures = os.path.realpath(FIXTURES)
    in_fixtures = os.path.commonpath([root, fixtures]) == fixtures
    fuzz = os.path.join(root, 'tests', 'fuzz')  # the harnesses: no unit of the lint reads them
    for top in MARK_DIRS:
        base = os.path.join(root, top)
        for d, dirs, files in os.walk(base):
            if (not in_fixtures and os.path.realpath(d) == fixtures) or d == fuzz:
                dirs[:] = []
                continue
            for name in files:
                if not name.endswith(SOURCE_SUFFIXES):
                    continue
                p = os.path.join(d, name)
                try:
                    with open(p, encoding='utf-8', errors='replace') as f:
                        text = f.read()
                except OSError:
                    continue
                if 'rules-lint' not in text:
                    continue
                rel = os.path.relpath(p, root)
                for i, line in enumerate(text.split('\n'), 1):
                    m = MARK.search(line)
                    if m:
                        marks[(rel, i)] = m.group(1).strip()
    return marks


# --changed (DESIGN 746): the units a change touches

UNITY_INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)


class Tree:
    """The tree's paths: a path is in the tree when it lies under the root as given or as resolved."""

    def __init__(self, given, real):
        self.prefixes = sorted({os.path.normpath(given).rstrip('/') + '/', real.rstrip('/') + '/'}, key=len,
                               reverse=True)

    def rel(self, path):
        path = os.path.normpath(path)
        for p in self.prefixes:
            if path.startswith(p):
                return path[len(p):]
        return None


def git(root, *args):
    r = subprocess.run(['git', '-C', root] + list(args), capture_output=True, text=True)
    return r.returncode, r.stdout, r.stderr


def changed_files(root, tree, base):
    """The files of the tree changed since the commit base: the committed and uncommitted changes (git diff base,
    deleted files included) and the untracked files."""
    code, top, err = git(root, 'rev-parse', '--show-toplevel')
    if code != 0:
        sys.stderr.write('rules_lint: --changed needs a git repository at %s: %s' % (root, err))
        sys.exit(2)
    code, _, err = git(root, 'rev-parse', '--verify', '--quiet', base + '^{commit}')
    if not base or code != 0:
        sys.stderr.write('rules_lint: --changed: no commit %r in %s\n' % (base, root))
        sys.exit(2)
    top = top.strip()
    names = set()
    for args in (('diff', '--name-only', '--no-renames', '-z', base),
                 ('ls-files', '--others', '--exclude-standard', '-z')):
        code, out, err = git(root, *args)
        if code != 0:
            sys.stderr.write('rules_lint: git %s failed: %s' % (' '.join(args), err))
            sys.exit(2)
        for name in out.split('\0'):
            if name:
                rel = tree.rel(os.path.join(top, name))
                if rel is not None:
                    names.add(rel)
    return sorted(names)


def unit_sources(path, tree):
    """The sources of the tree a unit compiles: its own file, or the files a unity unit includes."""
    rel = tree.rel(path)
    if rel is not None:
        return [rel]
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            text = f.read()
    except OSError:
        return []
    return [r for r in (tree.rel(os.path.join(os.path.dirname(path), m)) for m in UNITY_INCLUDE.findall(text)) if r]


def object_key(entry, base_dir):
    """The unit's object, relative to the top of its build: the name its dependency information has there."""
    out = entry.get('output')
    if not out:
        return None
    return os.path.normpath(os.path.relpath(os.path.join(entry['directory'], out), base_dir))


def find_build(root):
    """The newest build-* directory of the tree with a CMakeCache.txt (by the newest of its build logs)."""
    best = None
    for name in os.listdir(root):
        d = os.path.join(root, name)
        if not name.startswith('build-') or not os.path.isfile(os.path.join(d, 'CMakeCache.txt')):
            continue
        stamp = max(os.path.getmtime(p) for p in (os.path.join(d, n) for n in (
            'CMakeCache.txt', '.ninja_log', '.ninja_deps', 'Makefile', 'CMakeFiles')) if os.path.exists(p))
        if best is None or stamp > best[0]:
            best = (stamp, d)
    return best[1] if best else None


def prerequisites_ending(text, bases):
    """The words of a make-form dependency file that end in one of the names (a path with an escaped space is not
    one of the tree's): found by the name, then widened to the white space around it."""
    for b in bases:
        i = text.find(b)
        while i >= 0:
            j = i + len(b)
            if j == len(text) or text[j].isspace():
                k = max(text.rfind(' ', 0, i), text.rfind('\n', 0, i), text.rfind('\t', 0, i)) + 1
                yield text[k:j]
            i = text.find(b, j)


def read_ninja_deps(path):
    """Ninja's dependency log (the build's .ninja_deps, version 4): (paths, {output id: (start, end)} of the ids of
    its inputs, data), the last record of an output winning; None for a file of another form. A record cut short
    (an interrupted build) ends the reading."""
    try:
        with open(path, 'rb') as f:
            data = f.read()
    except OSError:
        return None
    if len(data) < 16 or not data.startswith(b'# ninjadeps\n') or struct.unpack_from('<i', data, 12)[0] != 4:
        return None
    paths, records = [], {}
    off, n = 16, len(data)
    while off + 4 <= n:
        size, = struct.unpack_from('<I', data, off)
        off += 4
        deps, size = size >> 31, size & 0x7fffffff
        if off + size > n:
            break
        if deps:
            if size < 12 or size % 4:
                break
            records[struct.unpack_from('<i', data, off)[0]] = (off + 12, off + size)
        else:
            if size < 4 or (~struct.unpack_from('<I', data, off + size - 4)[0]) & 0xffffffff != len(paths):
                break
            paths.append(data[off:off + size - 4].rstrip(b'\0').decode('utf-8', 'surrogateescape'))
        off += size
    return paths, records, data


def dependencies(build, tree, units, headers):
    """Which units the build has dependency information for, and which changed headers each of those includes:
    (source, covered units, {unit: {header}}). units: {unit: (object key, compile directory key)}."""
    covered, hits = set(), collections.defaultdict(set)
    if not build or not os.path.isdir(build):
        return None, covered, hits
    wanted = set(headers)
    names = {h: os.path.basename(h) for h in headers}
    bases = sorted(set(names.values()))
    files = 0
    for unit, (key, cwd) in units.items():
        if not key:
            continue
        p = os.path.join(build, key + '.d')
        try:
            with open(p, encoding='utf-8', errors='replace') as f:
                text = f.read()
        except OSError:
            continue
        files += 1
        covered.add(unit)
        if not any(b in text for b in bases):
            continue
        where = os.path.join(build, cwd)
        for name in prerequisites_ending(text, bases):
            rel = tree.rel(os.path.join(where, name))
            if rel in wanted:
                hits[unit].add(rel)
    if files:
        return '%d dependency files (.d) of %s' % (files, build), covered, hits
    log = read_ninja_deps(os.path.join(build, '.ninja_deps'))
    if log is None:
        return None, covered, hits
    paths, records, data = log
    ids = {os.path.normpath(p): i for i, p in enumerate(paths)}
    header_ids = {}
    for i, p in enumerate(paths):
        if p.endswith(tuple(names.values())):
            rel = tree.rel(os.path.join(build, p))
            if rel in wanted:
                header_ids[i] = rel
    for unit, (key, _) in units.items():
        record = records.get(ids.get(key, -1))
        if record is None:
            continue
        covered.add(unit)
        if header_ids:
            inputs = array.array('i')
            inputs.frombytes(data[record[0]:record[1]])
            if sys.byteorder == 'big':
                inputs.byteswap()
            for i in set(header_ids).intersection(inputs):
                hits[unit].add(header_ids[i])
    if covered:
        return 'the dependency log (.ninja_deps) of %s, %d units' % (build, len(covered)), covered, hits
    return None, covered, hits


def module_of(rel):
    """The module that owns a header: the top directory under sgcl/ or src/ (sgcl/<m>.h is m's umbrella, sgcl/sgcl.h
    every module's, '*'), tests/<dir> for a header of the tests; None for a header at the top of tests/."""
    parts = rel.split('/')
    if parts[0] in ('sgcl', 'src'):
        if len(parts) == 2:
            stem = parts[1].rsplit('.', 1)[0]
            return '*' if stem == 'sgcl' else stem
        return parts[1]
    if parts[0] == 'tests' and len(parts) > 2:
        return 'tests/' + parts[1]
    return None


def in_module(sources, module):
    if module == '*':
        return True
    if module.startswith('tests/'):
        return any(s.startswith(module + '/') for s in sources)
    return any(s.startswith(('src/%s/' % module, 'tests/%s/' % module)) for s in sources)


def select_changed(chosen, root, tree, base, changed, build, base_dir):
    """The units of chosen that the files changed since base touch, with the lines that say why. A deleted file and
    a unit source that is no unit of chosen select nothing."""
    sources, by_source, units = {}, collections.defaultdict(list), {}
    for unit, (kind, entry) in chosen.items():
        sources[unit] = unit_sources(unit[0], tree)
        for s in sources[unit]:
            by_source[s].append(unit)
        key = object_key(entry, base_dir)
        units[unit] = (key, os.path.normpath(os.path.relpath(entry['directory'], base_dir)))
    ours = [c for c in changed if c.startswith(MARK_DIRS) and c.endswith(SOURCE_SUFFIXES)]
    deleted = [c for c in ours if not os.path.lexists(os.path.join(root, c))]
    present = [c for c in ours if os.path.lexists(os.path.join(root, c))]
    changed_sources = [c for c in present if c in by_source]
    no_unit = [c for c in present if c not in by_source and c.endswith(UNIT_SUFFIXES)]
    headers = [c for c in present if c not in by_source and not c.endswith(UNIT_SUFFIXES)]
    notes = ['rules_lint: --changed %s: %d files changed, %d sources of units, %d headers, %d deleted, %d sources of '
             'no unit, %d elsewhere' % (base, len(changed), len(changed_sources), len(headers), len(deleted),
                                       len(no_unit), len(changed) - len(ours))]
    for c in deleted:
        notes.append('rules_lint:   %s: deleted, selects nothing' % c)
    for c in no_unit:
        notes.append('rules_lint:   %s: the source of no unit of the compile database, selects nothing' % c)
    picked = set(u for s in changed_sources for u in by_source[s])
    if headers:
        source, covered, hits = dependencies(build, tree, units, headers)
        named = {h: sum(1 for u in hits if h in hits[u]) for h in headers}
        by_build = len(hits)
        # a unit of SGCL_SIMULATION the build never compiled (a build without SGCL_BUILD_SIMULATION): the files its
        # #include lines reach, every branch of #if followed (an over-count, never a miss: a header only the macro's
        # branches include, in its module or in another, is one no unit of the build names), and its twin's
        # dependency information too. A unit whose walk meets an #include by a macro takes its twin's alone, unless
        # a header no unit of the build names belongs to its module: then it is chosen by module below.
        wanted = set(headers)
        reach = MacroReach(root)
        twins = {tuple(sorted(sources[u])): u for u in chosen if u[1] == PLAIN and u in covered}
        unnamed = {h for h in headers if not named[h]}
        walked, open_walk = [], []
        for u in chosen:
            if u[1] != SIM or u in covered:
                continue
            files, computed = reach.closure(u[0], include_dirs(chosen[u][1], system=False))
            found = {r for r in (tree.rel(p) for p in files) if r in wanted}
            twin = twins.get(tuple(sorted(sources[u])))
            if twin in hits:
                found |= hits[twin]
            if computed:
                open_walk.append(u)
                if twin is None or (unnamed and any(in_module(sources[u], module_of(h) or '') for h in unnamed)):
                    if found:
                        hits[u] = found
                    continue
            covered.add(u)
            walked.append(u)
            if found:
                hits[u] = found
        by_deps = set(hits)
        uncovered = [u for u in chosen if u not in covered]
        modules = sorted({m for m in (module_of(h) for h in headers) if m})
        lost = [h for h in headers if module_of(h) is None]
        by_module = set(u for u in uncovered if any(in_module(sources[u], m) for m in modules))
        if source:
            notes.append('rules_lint: headers by %s: %d units include them' % (source, by_build))
            for h in headers:
                if not named[h]:
                    notes.append('rules_lint:   %s: no unit of the build includes it' % h)
            if uncovered:
                notes.append('rules_lint: %d units have no dependency information in the build: by module (%s), %d '
                             'of them' % (len(uncovered), ', '.join(modules) or 'none', len(by_module)))
        else:
            notes.append('rules_lint: no dependency information in %s: the units of the modules that own the changed '
                         'headers instead (%s), %d units' % (build or 'the tree (no build-* directory)',
                                                             ', '.join(modules) or 'none', len(by_module)))
        if walked or open_walk:
            notes.append('rules_lint: %d units of SGCL_SIMULATION the build never compiled: by their #include lines '
                         '(every branch of #if) and their twin\'s dependency information, %d of them include a changed '
                         'header' % (len(walked) + len(open_walk), sum(1 for u in walked + open_walk if u in hits)))
            if open_walk:
                notes.append('rules_lint:   %d of them include by a macro: their twin\'s dependency information '
                             'alone, or by module' % len(open_walk))
        for h in lost:
            notes.append('rules_lint:   %s: no module owns it, its units without dependency information are left '
                         'to the gate' % h)
        picked |= by_deps | by_module
    selected = collections.OrderedDict((p, v) for p, v in chosen.items() if p in picked)
    return selected, notes


def unit_kinds(chosen):
    return collections.Counter(k + (' SGCL_SIMULATION' if v == SIM else '') for (_, v), (k, _) in chosen.items())


def print_diagnostics(root, rows, bad_marks, failed, info, touched):
    """The findings of a --changed run as a compiler prints its diagnostics, for an editor and a build log: a
    baselined or marked one a warning, then the new ones and the bad marks as errors, each file by its full path.
    A warning is printed only when its file is in touched (None: every warning). (printed, withheld) warnings."""
    def where(rel):
        return os.path.join(root, rel)

    errors = []
    printed = withheld = 0
    for code, rel, line, details, state, only in sorted(rows, key=lambda r: (r[1], r[2], r[0])):
        if (code in INFO or state == 'road') and not info:
            continue
        level = 'error' if state == 'NEW' else 'note' if state in ('info', 'road') else 'warning'
        if level == 'warning':
            if touched is not None and rel not in touched:
                withheld += 1
                continue
            printed += 1
        more = ' (+%d more)' % (len(details) - 3) if len(details) > 3 else ''
        text = '%s:%d: %s: rules-lint %s %s%s%s: %s%s' % (
            where(rel), line, level, code, GATE.get(code) or INFO.get(code) or '?',
            '' if state in ('NEW', 'info') else ' [%s]' % state, ' (%s)' % only if only else '',
            ' ; '.join(details[:3]), more)
        if level == 'error':
            errors.append(text)
        else:
            print(text)
    for rel, n, text in bad_marks:
        errors.append('%s:%d: error: %s' % (where(rel), n, text))
    for text in errors:
        print(text)
    for path, code, err in sorted(failed):
        print('%s: error: rules-lint: the tool could not read this unit (status %d): %s' % (path, code, err))
    return printed, withheld


def main():
    ap = argparse.ArgumentParser(description='The library\'s rules lint.')
    ap.add_argument('--root', default=TREE, help='the tree (default: the one this script lies in)')
    ap.add_argument('--cdb', help='a directory with compile_commands.json to use instead of configuring the tree')
    ap.add_argument('--all-units', action='store_true', help='every unit of the compile database')
    ap.add_argument('--units', choices=('all', 'lib', 'tests'), default='all')
    ap.add_argument('--only', action='append', default=[], help='only the units whose path holds this text')
    ap.add_argument('-j', '--jobs', type=int, default=os.cpu_count() or 4)
    ap.add_argument('--baseline', default=None, help='the baseline file (default tools/rules_lint_baseline.txt)')
    ap.add_argument('--update-baseline', action='store_true', help='write the gate findings as the baseline')
    ap.add_argument('--info', action='store_true', help='list the information codes too')
    ap.add_argument('--json', help='write every finding to this file')
    ap.add_argument('--tool', help='a built tool to use instead of tools/rules_lint/build.sh')
    ap.add_argument('--changed', metavar='BASE',
                    help='only the units the change since the commit BASE touches (findings as diagnostics)')
    ap.add_argument('--build', metavar='DIR',
                    help='with --changed: the build directory whose dependency information maps the changed headers '
                         'to units (default: the newest build-* directory of the tree)')
    ap.add_argument('--all-warnings', action='store_true',
                    help='with --changed: every warning of the units read, not only those in the changed files')
    ap.add_argument('--plugin-path', action='store_true',
                    help='build the lint as a compiler plugin (tools/rules_lint/build.sh --plugin) and print its path')
    ap.add_argument('--memo', metavar='DIR',
                    help='a memo of every unit\'s output keyed by its inputs (tools/unit_memo.py, DESIGN 1341): a unit '
                         'whose inputs a run already read is not run again; the configure goes to DIR/cdb')
    ap.add_argument('--memo-verify', metavar='N', type=int, default=0,
                    help='with --memo: run N units the memo answered again and compare their outputs; a difference '
                         'drops the memo and exits 2')
    ap.add_argument('--without-roads', action='store_true',
                    help='the tool\'s old matchers\' steps alone, without the roads of package 1459 (DESIGN 1459): '
                         'the rows those roads must leave as they were')
    a = ap.parse_args()

    if a.plugin_path:
        print(build_tool(plugin=True))
        return
    root = os.path.realpath(a.root)
    baseline_path = a.baseline or os.path.join(root, 'tools', 'rules_lint_baseline.txt')
    changed = a.changed is not None
    partial = bool(a.only) or a.units != 'all' or changed
    if a.update_baseline and changed:
        sys.stderr.write('rules_lint: --changed never writes the baseline (run --update-baseline on the whole tree)\n')
        sys.exit(2)
    if a.update_baseline and partial:
        sys.stderr.write('rules_lint: --update-baseline needs the whole tree (no --only, no --units)\n')
        sys.exit(2)
    if a.build and not changed:
        sys.stderr.write('rules_lint: --build is read only with --changed\n')
        sys.exit(2)
    if a.all_warnings and not changed:
        sys.stderr.write('rules_lint: --all-warnings is read only with --changed\n')
        sys.exit(2)
    if (a.memo_verify < 0) or (a.memo_verify and not a.memo):
        sys.stderr.write('rules_lint: --memo-verify takes a number of at least 0, and --memo beside it\n')
        sys.exit(2)
    if a.memo and a.without_roads:
        # the memo's key holds the compile's arguments, not the tool's own flags (DESIGN 1341)
        sys.stderr.write('rules_lint: --without-roads is not read beside --memo\n')
        sys.exit(2)
    if a.memo and (changed or a.only or a.units != 'all'):
        # the memo serves the run of the whole tree (DESIGN 1341); the selections keep their meaning without it
        sys.stderr.write('rules_lint: --memo is read on a run of the whole tree alone, not beside --changed, --only '
                         'or --units\n')
        sys.exit(2)

    start = time.time()
    tool = a.tool or build_tool()
    tree = Tree(os.path.abspath(a.root), root)
    if changed:
        dep_build = os.path.realpath(a.build) if a.build else find_build(root)
        touched = changed_files(root, tree, a.changed)
        if not any(t.startswith(MARK_DIRS) and t.endswith(SOURCE_SUFFIXES) for t in touched):
            print('rules_lint: --changed %s: %d files changed, none a source or header of sgcl/, src/ or tests/: '
                  'no unit to read' % (a.changed, len(touched)))
            return
    build = None
    memo = UnitMemo(a.memo, tool, root, tool_args(), a.memo_verify) if a.memo else None
    timing = {}
    try:
        if a.cdb:
            db_path = os.path.join(a.cdb, 'compile_commands.json')
        elif memo:
            # one directory for every run of the memo, so that the compile commands name the same paths (the
            # generated headers' directory among them) and a unit's key stays; configured afresh every time
            db_path = configure(root, os.path.join(memo.memo.dir, 'cdb'), fresh=True)
        else:
            build = tempfile.mkdtemp(prefix='sgcl-rules-lint-cdb-')
            db_path = configure(root, build)
        with open(db_path) as f:
            db = json.load(f)
        chosen, twin, left_out, sim_note = select_units(db, root, a.units, a.all_units, tree)
        if sim_note:
            print(sim_note)
        if a.only:
            chosen = collections.OrderedDict((u, v) for u, v in chosen.items() if any(o in u[0] for o in a.only))
        kinds = unit_kinds(chosen)
        if not a.cdb and a.units != 'lib' and kinds['tests'] == 0 and not a.only:
            sys.stderr.write('rules_lint: the tree configured without its tests (is external/googletest empty?)\n')
            sys.exit(2)
        if changed:
            chosen, notes = select_changed(chosen, root, tree, a.changed, touched, dep_build,
                                           os.path.realpath(a.cdb) if a.cdb else build)
            kinds = unit_kinds(chosen)
            for line in notes:
                print(line)
            if not chosen:
                print('rules_lint: no unit to read')
                return
        configured = time.time()
        # a unit of the plain variant stands for its twin of SGCL_SIMULATION when the twin was left out, and is
        # paired with it when the twin is read too (after --only and --changed)
        twins = {u: 'mirrored' if t in left_out else 'paired' for u, t in twin.items()
                 if u in chosen and (t in left_out or t in chosen)}
        findings, managed, failed, skipped, fallbacks, tested = run_units(
            tool, root, chosen, a.jobs, tool_args(), twins, memo, timing,
            ['--no-roads'] if a.without_roads else [])
    finally:
        if build:
            shutil.rmtree(build, ignore_errors=True)
    elapsed = time.time() - start
    if memo and memo.differ:
        # the memo answered a unit with an output the tool no longer gives: its key missed an input, or the tool is
        # not deterministic; nothing it stored is trusted again
        dropped = memo.memo.drop()
        print('rules_lint: --memo-verify: %d of %d units differ from the memo (%s): the memo dropped (%d entries); '
              'run again without it' % (len(memo.differ), memo.verified, ', '.join(sorted(memo.differ)[:5]), dropped))
        sys.exit(2)
    join_start = time.time()

    sources = Sources(root)
    merged, reached, paired, param_fields, roads = normalise(findings, managed, tested, not partial)
    read = {v for (_, v) in chosen} | ({SIM} if 'mirrored' in twins.values() else set())

    def only(k):
        # the variant that alone gave the finding, when the run read both: a finding of SGCL_SIMULATION alone
        # always, one without it when a unit that gave it has a twin of SGCL_SIMULATION that was read (and did not
        # give it); a unit of the tests the variant never compiles says nothing of the macro
        if len(read) < 2 or len(reached[k]) != 1:
            return ''
        v = next(iter(reached[k]))
        return VARIANT_TEXT[v] if v == SIM or k in paired else ''

    baseline, notes = read_baseline(baseline_path)
    remaining = collections.Counter(baseline)
    marks_used = set()
    bad_marks = []
    rows = []  # (code, file, line, details, state, the variant that alone gave it or '')
    current = collections.Counter()
    for (code, rel, line) in sorted(merged, key=lambda k: (ORDER.index(k[0]) if k[0] in ORDER else 99, k[1], k[2])):
        details = sorted(merged[(code, rel, line)])
        mark = mark_of(sources, rel, line)
        if mark and not mark_covers(code, mark[1]):
            mark = None
        if mark:
            marks_used.add((rel, mark[0]))
            if not mark[1]:
                bad_marks.append((rel, mark[0], 'a rules-lint mark without a reason'))
            rows.append((code, rel, line, details, 'marked', only((code, rel, line))))
            continue
        # R3 is a gate code for its decided rows alone: an undecided one (a parameter of the maker's type no call of
        # the unit shows) is information (DESIGN 1076, the coordinator's word on the review's O3); the plugin's gateRow
        if code not in GATE or (code == 'R3' and named_answer(param_fields.get((code, rel, line), [])) != 'decided'):
            rows.append((code, rel, line, details, 'info', only((code, rel, line))))
            continue
        # a gate code's row that only the new roads of package 1459 found: information until its rows are read
        # (DESIGN 1459); it fails nothing, matches no baseline row and is never written to the baseline
        if roads.get((code, rel, line)):
            rows.append((code, rel, line, details, 'road', only((code, rel, line))))
            continue
        key = (code, rel, collapse(sources.line(rel, line)))
        current[key] += 1
        if remaining[key] > 0:
            remaining[key] -= 1
            rows.append((code, rel, line, details, 'baselined', only((code, rel, line))))
        else:
            rows.append((code, rel, line, details, 'NEW', only((code, rel, line))))

    def not_compiled(rel, n):
        # a line the preprocessor skipped (a branch of #if for another platform): its mark is that platform's to
        # check. The units without SGCL_SIMULATION skipped it, and so did those of the variant, where they skipped
        # anything in the file (a unit that read the file and skipped nothing in it leaves no record): a mark in the
        # #else of the macro, which the plain units read, is checked as before the variant was read, and one in a
        # branch of the macro is checked where the variant's units left a record of the file (its #else)
        def skips(variant):
            return any(lo <= n <= hi for lo, hi in skipped[variant].get(rel, ()))
        return skips(PLAIN) and (rel not in skipped[SIM] or skips(SIM))

    if not partial:
        for (rel, n), reason in sorted(scan_marks(root).items()):
            if (rel, n) not in marks_used and not not_compiled(rel, n):
                bad_marks.append((rel, n, 'a rules-lint mark with no finding on its line (%s)' % (reason or '-')))

    warnings = ''
    if changed:
        printed, withheld = print_diagnostics(root, rows, bad_marks, failed, a.info,
                                              None if a.all_warnings else set(touched))
        warnings = ' (warnings: %d printed, %d withheld%s)' % (
            printed, withheld, ' outside the changed files, --all-warnings prints them' if withheld else '')
    by_code = collections.OrderedDict((c, []) for c in ORDER)
    for r in rows:
        by_code.setdefault(r[0], []).append(r)
    for code, items in ([] if changed else by_code.items()):
        if not items:
            continue
        info = code in INFO
        title = (GATE.get(code) or INFO.get(code) or '?')
        states = collections.Counter(r[4] for r in items)
        summary = ', '.join('%d %s' % (n, s) for s, n in sorted(states.items()))
        print('== %s %s: %d (%s)%s' % (code, title, len(items), summary, ' [information]' if info else ''))
        if info and not a.info:
            continue
        for _, rel, line, details, state, alone in items:
            more = ' (+%d more)' % (len(details) - 3) if len(details) > 3 else ''
            print('  %s:%d: [%s]%s %s%s' % (rel, line, state, ' (%s)' % alone if alone else '', ' ; '.join(details[:3]),
                                            more))
    if bad_marks and not changed:
        print('== marks')
        for m in bad_marks:
            print('  %s:%d: %s' % m)
    fixed = sum(remaining.values())
    if fixed and not partial:
        print('== %d baseline %s nothing any more (fixed: run --update-baseline)' %
              (fixed, 'entry matches' if fixed == 1 else 'entries match'))
        for k in sorted(remaining.elements()):
            print('  %s %s: %s' % k)
    for path, code, err in ([] if changed else sorted(failed)):
        shown = os.path.relpath(path, root) if path.startswith(root) else path
        print('== unit failed (%d): %s: %s' % (code, shown, err))
    # V3's fallback: a coroutine whose body clang built no control-flow graph of, read in the order of the source,
    # which may miss a path; every unit that took it is listed, so that a miss leaves a trace
    for unit, who, rel, line in sorted(fallbacks):
        shown = os.path.relpath(unit, root) if unit.startswith(root) else unit
        print('fallback: %s %s (%s:%d, V3 in the order of the source)' % (shown, who, rel, line))

    if a.json:
        def row(c, r, l, d, s):
            out = {'code': c, 'file': r, 'line': l, 'details': d, 'state': s, 'variants': sorted(reached[(c, r, l)])}
            if roads.get((c, r, l)):
                out['roads'] = sorted(roads[(c, r, l)])  # the new roads of package 1459 that found it
            # V8-V10: the function, the parameter, its type, the answer and the form asked, of the first parameter
            # on the line, and every parameter's under 'params'
            if c in NAMED_CODES:
                # DESIGN 1042: the name, the kind, the answer and why of the first unit's finding, the answer resolved
                # over every unit's, and every unit's under 'items'
                # the row's kind is the one most of its items carry (the units that saw it), never chosen by its
                # spelling; a kind a unit gives for not holding a body (H4's, DESIGN 1052) yields to a unit's that
                # holds it; then a decided item first
                got = param_fields.get((c, r, l), [])
                kinds = collections.Counter(i.get('kind', '') for i in got)
                items = sorted(got, key=lambda i: (i.get('kind', '') in UNSEEN_KINDS, -kinds[i.get('kind', '')],
                                                   i.get('answer') != 'decided',
                                                   i.get('name', ''), i.get('kind', '')))
                if items:
                    out.update(items[0])
                    out['answer'] = named_answer(items)
                    out['items'] = items
                return out
            params = sorted(param_fields.get((c, r, l), []), key=lambda p: (p.get('function', ''), p.get('param', '')))
            if params:
                out.update(params[0])
                out['params'] = params
            return out
        with open(a.json, 'w') as f:
            json.dump([row(c, r, l, d, s) for c, r, l, d, s, _ in rows], f, indent=0)
    if a.update_baseline and not failed:
        write_baseline(baseline_path, current, notes)
        print('rules_lint: baseline written, %d entries' % sum(current.values()))

    new = sum(1 for r in rows if r[4] == 'NEW')
    counts = collections.Counter(r[0] for r in rows)
    if memo:
        pruned = memo.memo.prune()
        print('rules_lint: memo %s: %s; %d verified; keys %.1f s, parse %.1f s, join %.1f s; %d pruned' % (
            memo.memo.dir, memo.memo.summary(), memo.verified, memo.key_seconds, timing.get('parse', 0),
            time.time() - join_start, pruned))
    # the baseline's rows that name no owner (no note in their fourth field), counted where the whole tree was read
    if not partial and not changed:
        print('rules_lint: %d of %d baseline rows without an owner note' % (
            unowned(baseline, notes), sum(baseline.values())))
        # the lines of sgcl/ and src/ in branches no unit read (N.19 of design-review-N, package 1459): the
        # preprocessor's skipped ranges, as the marks read them (not_compiled): an upper bound, a range one unit
        # skipped being one another unit of the same variant may have read
        lines, files = unread_lines(skipped)
        print('rules_lint: %d lines of sgcl/ and src/ in %d files lie in branches the run did not read' % (lines, files))
        # the codes with no row in the tree, NEW, baselined, marked or information, each with its fixture lines
        quiet = [c for c in ORDER if not counts[c]]
        if quiet:
            expected = fixture_counts(root)
            print('rules_lint: codes with no row in the tree: %s' % ', '.join(
                '%s (%d fixture lines)' % (c, expected.get(c, 0)) for c in quiet))
    print('rules_lint: %d units (%s) in %.0f s (configure %.0f s), %d new, %d baselined, %d marked, %d fallback, '
          '%d by a new road%s; per code: %s' % (
        len(chosen), ', '.join('%d %s' % (n, k) for k, n in sorted(kinds.items())), elapsed, configured - start,
        new, sum(1 for r in rows if r[4] == 'baselined'), sum(1 for r in rows if r[4] == 'marked'), len(fallbacks),
        sum(1 for r in rows if r[4] == 'road'), warnings,
        ' '.join('%s=%d' % (c, counts[c]) for c in ORDER if counts[c])))
    if failed:
        sys.exit(2)
    if (new and not a.update_baseline) or bad_marks:
        sys.exit(1)


if __name__ == '__main__':
    main()
