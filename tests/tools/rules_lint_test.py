#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The test of the rules lint, tools/rules_lint.py and its clang tool (DESIGN 641).

The fixtures, tests/tools/rules_lint/fixtures, are a small tree of their own
(sgcl/ with a public header and files under the paths of the rules'
exceptions, src/ with the units, tests/ with a unit of the tests), read with
the headers of the tree this test lies in. Every line of a fixture that the
lint must report carries `// expect: CODE[/state]` (several codes comma
separated; the state is NEW for a gate code and info for an information code
unless given, `marked` for a line a `rules-lint: ok` mark covers, `road` for a
row of a gate code that only a road of package 1459 finds, information until
its rows are read, DESIGN 1459), and a clean
case says `// expect: none`; a line with no expectation must give nothing. The
fixtures are copied into a scratch directory with a compile database of their
own, and the driver is run over them:

  1. with no baseline: the findings are exactly the expected lines, codes and
     states, and the run fails (new findings); H1's detail names the plain
     entry that returns a coroutine, M1's the handle whose state a record is
     (sgcl/fixture/handles.hxx, sgcl/fixture/plain.hxx, DESIGN 873); the
     summary lists the one coroutine V3 read in the order of the source,
     `fallback: src/awaits.cxx fixture_fallback` (DESIGN 918); the rows of
     V8-V10 carry the function, the type, the answer and the form asked,
     and the answers of sgcl/fixture/elements.hxx's two units are one per
     parameter: the unit with the body replaces the other's "undecided", a
     template one unit's instantiation keeps is kept, an exempt parameter
     stays out (DESIGN 1031); an insert through a pointer keeps, a std
     callee that may store through another argument and a structured
     binding are undecided, bytes handed to a coroutine are kept; the tool
     run on src/fan.cxx alone walks each helper of its fan once (its
     {"walks": N} line), not once per call site (DESIGN 1031, fix round 1),
     and the answers of sgcl/fixture/order.hxx's chains are those a walk of
     each function alone gives, whatever the unit walked before (fix round 2);
     the rows of the escape codes (DESIGN 1042) carry the name, the kind,
     the answer ("decided" or "undecided") and why, every unit's under
     'items', and the kinds and answers the fixtures fix (sgcl/fixture/
     escape.hxx, src/escape.cxx, src/escape_user.cxx, which holds none of
     the bodies: its undecided rows of H3 join the decided ones of the unit
     that holds them), no file:line in their details (fix round 1); the
     seven codes of DESIGN 1052 (V11, V12, H4, H5, P4, R3, K5) the same
     fields, each with rows (sgcl/fixture/seven.hxx, src/seven.cxx,
     tests/seven_test.cxx): H4 and H5 list a handle the tests' unit does
     not construct empty or assert sgcl::req::handle of, and H4's kind is
     that of the unit holding the default constructor; T3 of package 1135
     (src/plain_read.cxx) lists the steal's copies before its claim
     (decided), the owner's own pop (undecided), a dereference before
     a claim, a claim through an atomic_ref of a member (parentheses,
     braces, deduced, a named one), a steal inside a lambda, a member of an
     element and one through a reference bound to the element, an element
     of an element, and nothing of a copy after the claim (in a lambda
     too), an atomic_ref load before it, a copy with no compare-exchange
     or a claim of another object; E7 of package 1149 (src/across.cxx,
     src/across_defs.cxx, src/across_more.cxx) lists in a noexcept function
     a throw of another unit (directly, through the unit's function, a
     header's inline function and a third unit; a constructor), naming the
     other unit's function and its type, a callee no unit holds the body
     of (undecided), and a throw a handler of another type lets through
     (here and across units, a base's handler catching), and none where a
     handler of the type, of a base or of all takes it, and a call of a
     function whose summary its bounds cut, of another unit or of its own,
     undecided (fix round 1); since package 1481 (src/slots.cxx,
     src/slots_defs.cxx, src/slots_shared.hxx) a rethrow of an
     exception_ptr lets out what the captures into it hold (a local in
     the reactor's walk of wakes and its mutant, an out-parameter and a
     waiter's field another unit fills, a field a helper a handler calls
     fills), a task's wait and co_await what its coroutine lets out
     (through the call, a local, spawn; a parameter not traced), a
     `throw;` around a thread's start std::system_error, also a vector's
     emplace_back of a std::thread (an int's none) and the channel's close
     of the library through two parameters to a start of a class deriving
     from std::thread in a third unit, each both ways; since its fix round 1
     (src/slots_callable.cxx, src/slots_forms.cxx) an unseen callable
     (sgcl::function, a pointer, std::function, a virtual of a class not
     final) and a slot whose address a reference lets out hold any exception,
     and each slot form and table line holds both ways; since its fix
     round 2 (src/slots_apart.cxx, src/slots_apart_defs.cxx) a parameter
     of another unit's function that unit walks and leaves unwritten adds
     nothing (a function's and a constructor's), one it writes gives its
     type,
     and a capture the walk cannot read (a call through a pointer, an
     address that leaves, a field no unit writes) any exception; W4 lists the wakes
     of a noexcept lambda's body (the review of DESIGN 1130, L1) wherever
     the lambda stands (called, handed to a thread or a std::function,
     stored), one row for a lambda read both where it stands and where
     it is called (fix round 1), and in a constructor a wake on a part
     the constructor named before it (its address, an argument, this
     handed out), not one on a part called alone or named after (package
     1467); U1 (package 1467: sgcl/fixture/bindings.hxx, src/bindings.cxx)
     the same fields, a call through the unique_ptr and a constructor's
     call of a method of this decided per called method, listed where the
     walk through methods of the object, of a part and functions given
     either reaches a binding, undecided where it reaches a body no unit
     holds; since package 1481 (src/bindings_defs.cxx, src/bindings_more.cxx)
     the body another unit holds decides the row by that unit's answer
     (none drops it, a binding decides it with the way joined, a body no
     unit holds or a cycle of two units leaves it undecided, the body it
     waits for a field of the row), and the walk follows an explicit cast
     of this, a local reference or pointer to the object and a lambda
     called where it is written; P4 lists no erasure for a node map's end() kept, one for an
     end() assigned another position or moved off the end (stepped by its
     own --, std::advance, std::swap, a helper by reference: the fix round); G3 knows an admission by a count
     compared or a cap of connections by its name, a check in the started
     task before its first read answering the start (package 1467: a size
     bound and a cap of no connection are none; package 1481: a cap by a
     count's name alone, a helper's read before its check counted, a started
     body of src/net/later_net_defs.cxx decided by that unit's answer); W6 of package 1234 (src/blocking_waits.cxx,
     tests/blocking_waits_test.cxx) lists in a coroutine (a coroutine
     lambda's, a template's in its instantiation, a test's) the thread's
     forms of async (an operation's, a task's, a promise's, an event's, a
     sleep's and a select's wait(), the mutexes' lock() and lock_shared()
     and a std guard over one, a condition variable's wait over a lock, a
     range-for over a channel) and a method x beside async_x (a base's
     too), and none for the awaited forms, a deferred guard, a select with
     an otherwise case, a close with no async_close, a lambda that is no
     coroutine, a function that is no coroutine; T4 of package 1391
     (src/relaxed_stores.cxx) lists a store of a tracked word weaker than
     release after which a path reaches the end with no release fence and
     no acq_rel or seq_cst operation (alone, beside a path with a fence,
     before an acquire fence or a release store, a fence only in the next
     turn of a loop, a return or a throw before the fence, a compare-
     exchange with an acquire success, an atomic_ref's store, an exchange,
     a lambda's store, a marked one, the two range builds of the tree cut
     with their fence taken out), undecided where every such path calls a
     function the lint does not read, and none with a release fence or an
     acq_rel or seq_cst operation after it on every path, a fence in the
     same turn of a loop, a store of null, a release store, an order that
     is no constant, the two range builds with their fence; since package
     1401 only a fence or an acq_rel or seq_cst read-modify-write ends the
     search (a seq_cst store, `=`, clear() and std's atomic_store_explicit
     after it listed; std's atomic_fetch_add_explicit and atomic_exchange
     end it), a call or a construction (a constructor, a new-expression)
     that may throw before the fence gives an undecided row (to the end,
     or to a handler that returns), a temporary stored is a kind of its
     own, a converted tracked_ptr a variable holds and a fence after the
     loop give none; M1 and M2 of package 1401 (src/counted.cxx) read a
     counted member as counted (no row; named beside a plain one; a row
     for a std container of counted ones, a counted container of plain
     ones, a class whose `counted:` begins a wrapped prose line), M3 lists
     a counted type in static or thread_local storage (a static member at
     its definition alone), in a record held there, as a function's static
     and as the local of a call that never suspends (undecided where moved
     or swapped; none where returned, a reference, a pointer, a
     coroutine's), M4 a coroutine's local or by-value parameter of the
     ordinary allocator across a co_await (none for a counted one, a scope
     ended before it, an await in the initializer alone), M5 a managed
     array without tracked words grown by its holder (decided where also
     shrunk; none where handed out as a slice, holding tracked words, grown
     in the constructor alone, of a record never made managed, a class
     template's field whose element its user's type makes), and T5 (src/core/detail/collector.h, an
     engine file by its path, src/collector_walk.cxx) the collector's
     accesses the thread sanitizer sees to a record reached from a page's
     slot in the walk and the check cut before package 1381's fixes, and
     none in their fixed forms, a record reached otherwise or a class that
     is not the collector; W7 of package 1437 (sgcl/fixture/locks.hxx,
     src/locks.cxx, src/locks_defs.cxx) lists package 1433's two ssh
     shapes cut from 307442f92 (the refused write's four functions across
     the two units and in the unit holding _start_out's body, the close
     under the channel's own lock), a member's lock() held across a call,
     an unlock in a branch, a lambda called under the lock, an async mutex
     held across a co_await of a task that takes it, two objects of one
     type (marked), each naming its way, and none for the tip's fixed
     forms, a lock let go of before the call, two members, a lock the
     callee does not take, a deferred guard, a task started, not awaited;
     K6 of package 1583 (src/secret_codec.cxx) lists a secret's bytes coded
     by encoding's codecs (a method, a static form, a module's object, an
     encoder's write), a Radix of the module's own, a table of a function's
     own, a wrapper and a coder named as one (undecided), a secret being a
     secret form, its view, a parameter K1 names, a buffer a secret form
     takes later or one the random source fills (in a lambda too), a MAC
     under a key undecided, a dump of every byte through hex digits under
     any name (log_key's) and a wrapper whose value is no text handing on its
     parameter or a member of it, plain text decoded into a secret form (into
     a secret form), and none for the same roads through crypto's
     constant-time coder, a coder given no secret and a size query, an escape
     reading hex digits under a branch on its character, a wrapper handing on
     a value computed from its input, a decoding into plain memory, a mark
     naming K6 covering its row and one of another code not;
     the D3 rows of src/roads_beside.cxx whose left side a road reaches
     hold the old copy on the right beside the road's store, NEW (the fix
     round of package 1459);
  1a. the same fixtures with --without-roads (the tool's --no-roads): every
     row of that run stands in the run of case 1 in the same state, holding
     its findings and found by an old road (no "roads"), every row of case 1
     no road found is one of them, and none of that run carries a road (the
     fix round of package 1459: a breach written the old way keeps its old
     state, whatever a road reads before it or in its place);
  2. --update-baseline, then a run: every gate finding baselined, exit 0;
     no row of an information code written; a note in the fourth field of
     one of two rows of a key keeps the row matching, a run counts the rows
     without one (its twin among them), and --update-baseline keeps the
     note on one row of the key alone;
  3. three lines inserted above the findings of a file: still baselined;
  4. a new B1 line: one NEW finding there, exit 1;
  5. a mark on a line with no finding, then a mark with no reason: exit 1,
     each named;
  6. a baselined finding removed: exit 0, the entry reported as fixed;
  7. a unit that does not compile: exit 2, the unit named.

Then --changed (DESIGN 746), over a scratch git repository holding a fresh
copy of the fixtures and one unit more, src/fixture/uses_api.cxx (the only
unit of the module fixture, which owns sgcl/fixture/api.hxx; src/api.cxx
includes the header too), its baseline written by a whole run, and the
dependency file of every unit made by the compiler's -M:

  8. a committed change of src/bytes.cxx: that unit alone is read, its
     baselined findings printed as `path:line: warning: rules-lint ...`;
  9. a new B1 line in it, uncommitted: exit 1, `path:line: error: ...`;
 10. a changed header: the two units whose .d name it, no other;
 11. a build directory with no dependency files: the units of the module,
     src/fixture/uses_api.cxx alone, and the output says so;
 12. one .d missing: that unit by module, the others by their .d;
 13. Ninja's .ninja_deps in place of the files (when ninja is there; without
     it the case says SKIP and the last line counts it);
 14. nothing changed: no unit read; --update-baseline with --changed refused;
 15. a deleted unit (gone from the compile database, as a configure drops
     it): it selects nothing, and the output says so;
 16. an untracked .cxx that is no unit of the compile database: the same;
 17. a changed unit that includes a header with a baselined finding: the
     header's warning is withheld and counted, the changed file's own
     warnings printed; with --all-warnings every warning is printed.
Every --changed run leaves the tree, the build directories and the baseline
as they were.

Then the compiler plugin (DESIGN 751), the same source built by
tools/rules_lint/build.sh --plugin and loaded with -fplugin= into Homebrew's
clang (the LLVM the tool is built with, the compiler of the agent-* presets),
over a third copy of the fixtures compiled as the agents' builds compile
(-nostdinc++ and the SDK's libc++):

 18. every fixture compiled with the plugin and no baseline gives the codes
     of the tool at the same files and lines: a NEW finding an error (the
     compile fails, no object is written), a marked one a warning (-all-warnings
     given, so that a marked line of a header shows: K1 lives in public headers
     alone), an information code a remark (-info given), with the tool's
     titles; a unit named relative to the compile's directory gives the
     same; the coroutine V3 read in the order
     of the source is a warning of its unit alone, once (DESIGN 918); V8
     and V9 compared as one code, at the lines a unit with the body
     answers: the plugin gives each unit's own answer (DESIGN 1031); H4
     and H5 left out, the whole tree's (one unit cannot tell what the
     tests hold; DESIGN 1052);
 19. with the baseline the tool wrote, every gate finding is a warning
     [baselined] and every unit compiles; a new B1 line is an error at its
     line that fails that compile, the others stay warnings;
 20. a mark without a reason: an error at the mark's line, the compile fails;
 21. the warnings of a header the unit includes are withheld (maker.h:16),
     the unit's own printed; -all-warnings prints the header's too;
 22. `tools/rules_lint.py --plugin-path` prints the plugin's path; without
     an LLVM (LLVM= an empty directory) it exits 77 with the lint's message;
 23. build.sh is in the hash of the binaries it builds: a copy of the lint's
     directory finds the plugin built, and an edit of its build.sh alone
     builds the plugin anew.
 29. (run before 22) every unit compiled again with a forced-include header that
     begins with `#pragma clang system_header` and includes the unit's own
     headers, as CMake's precompiled header does (DESIGN 1285): the same
     diagnostics as its plain compile, file, line, code, level and state, the
     information codes included; concat_keeper's V11 (a string kept through
     string::concat, a function of the tree and so a system header's under the
     pragma) among them.
 30. (run before 22) every unit compiled again under a precompiled header of
     that forced-include header, built as CMake builds one (an empty unit with
     the header forced, -x c++-header, -fpch-instantiate-templates) by a
     compile with the plugin (DESIGN 1290), all with the baseline of case 19
     (a new finding of a held header would fail the header's compile), `info`,
     `all-warnings`, `all-details` (every detail of a row) and `show-walk`
     (the walk a unit took): the header's compile and the unit's together
     give every detail of the unit's plain compile, the unit nothing more;
     what the header's compile gives beyond (its places decided without a
     unit's bodies, an include read from it) is counted and listed; held.cxx
     walks its own declarations, held_defines.cxx (a body of a function the
     header uses) the header whole, more than half of the units their own;
     each kind of loss of sgcl/fixture/held.hxx is a finding at a line of the
     header that the unit gives and the header's compile does not: a
     specialization of the header's template the unit makes, a member body and
     a default member initializer it instantiates, the header's managed types
     read at the unit's field and the unit's read at the header's field and
     destructor (P1, D3), a held function's body read through the unit's call
     (E4), a mark on a line of the header, the handle of the header M1 names
     for the unit's state, the unit's explicit instantiations of a held
     function template, of a held member template and of a specialization
     the header made (fix round 1); E4 at held_caller's call to the body
     held_defines.cxx gives; and held_pure.cxx, the body of a held pure
     virtual function (no use of it clang marks), walks whole, E4 at
     held_pure_call's call its; R4 (package 1275) in the unit's unit_open,
     decided only by held_throws' body that the unit's call reaches, a kind
     of loss, and R4 at held.hxx's held_open_throws, a place of the header
     alone (a method of the open object no throw), the header's compile's
     as plain. A plugin that skips one of its steps (the seed
     of the managed types, the specializations made, the held declarations
     a unit completes, the records a unit adds to, the held bodies reached,
     the held places the unit's sets decide, the explicit instantiations, the
     whole walk of a unit that defines what the header uses or a held pure
     virtual function) fails one of these checks;
 31. a header compiled without the plugin, and one compiled with other
     directories (`dirs=`): src/held.cxx walks whole, its diagnostics those of
     its plain compile, held.hxx's own C1 (HeldOwn) among them.

Then the variant of SGCL_SIMULATION (DESIGN 806), over a scratch git
repository holding tests/tools/rules_lint/sim_fixtures, each unit in the
compile database twice, without the macro and with -DSGCL_SIMULATION=1, and
the dependency files of the plain units alone (a build without
SGCL_BUILD_SIMULATION):

 24. a finding only under SGCL_SIMULATION is reported, "(only under
     SGCL_SIMULATION)"; one of both variants once, with no variant named; one
     only without the macro "(only without SGCL_SIMULATION)"; the twin under
     the macro of a unit whose files do not name it is left out, and its
     unit's finding stands for both variants;
 25. --update-baseline writes the row only the variant reaches; a run then
     finds it baselined, not stale, and --update-baseline keeps it;
 26. --changed with a changed header reads its unit in both variants, the
     variant the build never compiled by its #include lines; the unit of the
     variant of another module that does not include the header is not read;
 27. --changed with a header only the macro's branches include (named by no
     twin's dependency information), in its module and in another
     (src/other/user.cxx): both units of the variant are read;
 28. a mark with no finding in the #else of SGCL_SIMULATION, which the plain
     units read, fails the whole-tree run, as before the variant was read;
     so does one in the branch of the macro of a file whose #else the units
     of the variant skipped; one in a branch no unit compiles (_WIN32) does
     not.

--memo (DESIGN 1341), over a copy of the fixtures read through a compile
database of three units (src/two.cxx, which holds TwoCore::arm's body;
src/two_user.cxx, whose instantiation of TwoQueueState::push hands the
maker's word to arm, an R3 row joined across the two units; src/bytes.cxx),
with a mark added on the joined row's line of sgcl/fixture/two.hxx:
 32. a run with an empty memo and a run with the full memo give the JSON, the
     exit status and the report of a run without the memo, byte for byte; the
     first runs every unit and stores it, the second runs none;
 33. arm's body changed so that it no longer gives its keep to add_timer: a
     memo run reads src/two.cxx again and src/two_user.cxx from the memo, and
     still drops the joined R3 row and reports the mark on two.hxx left
     without its finding, as the run without the memo does (what a run of
     --changed, which reads src/two.cxx alone, cannot join);
 34. the memo's entries altered: --memo-verify runs the units again, finds
     the difference, drops every entry and exits 2;
 35. --memo-verify without --memo, or below 0, and a --memo directory that
     holds other files exit 2;
 36. C1 and tools/lint_shared_ptr.py read one list of exceptions (package
     1459, N.19 of design-review-N): the files the tool leaves C1's std
     shared ownership in are lint_shared_ptr's ALLOWED (sgcl/core/box_ptr.h
     of the fixtures is one, tests/roads_shared_test.cxx holds a line its
     mark passes); and case 1's summary counts the lines of sgcl/ and src/ in
     branches the run did not read.

Package 1506's fixtures, read by case 1's expect: lines and its texts: E7's
five starts under a quiet scope (src/quiet_starts.cxx with .hxx and
_defs.cxx: the workers' start, whose throw; a test of the scope's count lets
run only while it is zero, taken, also from another unit; the pool's, the
reactor's two and the timers' rows; a handler that reads no count E4's; a
throw; the test lets run only inside a quiet scope, one beside the test and
one after a test that returns first E4's (fix round 1), one in the
else-branch of a test that fails where the count is zero taken; each start
caught by its own handler none); a pure virtual's call no row, its capture any exception
(src/slots_callable.cxx); U1's join of a const void* parameter
(UntypedPlaced dropped, UntypedFar waiting for elsewhere_untyped); R1 in
the types of std and in static and thread storage (src/roots_held.cxx); W8
(src/sweep_locks.cxx, .hxx, src/sweep_locks_far.cxx: a make_tracked, a call
reaching one, a root_ptr made and one moved into a std::vector under a lock
~Item takes, in the unit and from another, a member lock its destructor takes
on the dying object alone listed, none before the lock, after its unlock, in
a lambda called after it or under another lock); G7
(src/encoding/size_arith.cxx); S9 (sgcl/fixture/system_ints.hxx,
src/system_ints.cxx); W9 (src/thread_locks.cxx: a guard declared and one made
by a functional cast); P5 (src/paths_nul.cxx: the text whole, through a
function of the unit, joined into a path by +, += and append).

  tests/tools/rules_lint_test.py [--keep DIR] [--tool PATH] [--plugin PATH] [-j N]

-j N (--jobs N) is the parallelism of the driver's runs, eight by default
(DESIGN 924): the RULES section 8 share of a machine several agents build on.
--tool runs another build of the clang tool on the same fixtures (the tool of
93b1da9f7 misses the braced C4 cases, the unique_ptr with a deleter of its
own and the aliases outside aliases.h, and fails on the mark under #if).
--plugin runs another build of the plugin on the same fixtures (case 22 then
names the difference: --plugin-path prints the plugin build.sh builds).

Exit status 0 when every check passes, 77 (a skip for ctest) when there is no
LLVM to build the tool and the plugin with (tools/rules_lint/build.sh).
"""

import argparse
import collections
import concurrent.futures
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
FIXTURES = os.path.join(HERE, 'rules_lint', 'fixtures')
SIM_FIXTURES = os.path.join(HERE, 'rules_lint', 'sim_fixtures')
JOBS = 8   # the driver's parallelism (-j), set by main
DRIVER = os.path.join(TREE, 'tools', 'rules_lint.py')
BUILD_SH = os.path.join(TREE, 'tools', 'rules_lint', 'build.sh')
LLVM = os.environ.get('LLVM', '/opt/homebrew/opt/llvm')
PLUGIN_ARG = '-fplugin-arg-sgcl_rules_lint-'
DIAGNOSTIC = re.compile(r'^(?P<file>[^:\n]+):(?P<line>\d+):\d+: (?P<level>error|warning|remark): rules-lint '
                        r'(?P<code>[A-Z]\d+) (?P<title>.*?)(?: \[(?P<state>\w+)\])?: (?P<text>.*)$', re.M)
EXPECT = re.compile(r'expect:\s*([A-Za-z0-9/, ]+?)(?::|$|\s{2,}|\s*//)')
ESCAPE = {'K2', 'H3', 'K3', 'K4', 'L1', 'E5', 'M2', 'P2', 'S4'}  # the information codes of DESIGN 1042
SEVEN = {'V11', 'V12', 'H4', 'H5', 'P4', 'R3', 'K5'}  # those of DESIGN 1052, the same fields
TWO = {'S5', 'R4', 'V13'}  # those of DESIGN 1076, the same fields
LATER = {'X3', 'G3', 'G4'}  # those of package 1084, the same fields
PLAIN = {'T3'}  # that of package 1135, the same fields
ACROSS = {'E7'}  # that of package 1149, the same fields
STORES = {'G6'}  # that of package 1270, the same fields
RELAXED = {'T4'}  # that of package 1391, the same fields
COUNTED = {'M3', 'M4', 'M5', 'T5'}  # those of package 1401, the same fields
LOCKS = {'W7'}  # that of package 1437, the same fields
BOUND = {'U1'}  # U1 since package 1467: decided per called method, the same fields
KEPT = {'P6'}  # that of package 1517, the same fields
CODED = {'K6'}  # that of package 1583, the same fields
ESCAPE |= SEVEN | TWO | LATER | PLAIN | ACROSS | STORES | RELAXED | COUNTED | LOCKS | BOUND | KEPT | CODED
# V11 and R3 gate codes since DESIGN 1071 point 6 (package 1076), named rows still
GATE = {'C1', 'C2', 'C3', 'C4', 'C5', 'C6', 'B1', 'B2', 'A1', 'D1', 'D2', 'S1', 'S3', 'X1', 'V1', 'K1', 'W1', 'D3', 'W2', 'V2',
        'V3', 'T2', 'G2', 'I1', 'A2', 'E4', 'F1', 'V4', 'V11', 'R3', 'W4'}

failures = []
skipped = []


def check(cond, what):
    if not cond:
        failures.append(what)
        print('FAIL: ' + what)


def expectations(root):
    """{(file, line): {code: state}} of every fixture line with an expectation; 'none' gives an empty dict."""
    out = {}
    for d, _, files in os.walk(root):
        for name in files:
            if not name.endswith(('.cxx', '.hxx', '.h')):
                continue
            p = os.path.join(d, name)
            rel = os.path.relpath(p, root)
            with open(p, encoding='utf-8') as f:
                for i, line in enumerate(f.read().split('\n'), 1):
                    m = EXPECT.search(line)
                    if not m:
                        continue
                    codes = {}
                    for item in m.group(1).replace(',', ' ').split():
                        if item == 'none':
                            continue
                        code, _, state = item.partition('/')
                        codes[code] = state or ('NEW' if code in GATE else 'info')
                    out[(rel, i)] = codes
    return out


def write_cdb(root):
    entries = []
    for top in ('src', 'tests'):
        for d, _, files in os.walk(os.path.join(root, top)):
            for name in sorted(files):
                if name.endswith('.cxx'):
                    f = os.path.join(d, name)
                    std = '-std=gnu++23' if name.endswith('23.cxx') else '-std=gnu++20'  # a unit of C++23 alone
                    entries.append({'directory': root, 'file': f,
                                    'arguments': ['c++', std, '-O3', '-DNDEBUG', '-I' + TREE, '-c', f,
                                                  '-o', f + '.o']})
    cdb = os.path.join(root, 'cdb')
    os.makedirs(cdb, exist_ok=True)
    with open(os.path.join(cdb, 'compile_commands.json'), 'w') as f:
        json.dump(entries, f)
    return cdb, len(entries)


def note_rows(path):
    """Every other entry of a baseline given an owner note in a fourth field (DESIGN 1042), which no reader counts
    as part of the entry: the driver and the plugin (tools/rules_lint/baseline.h) baseline the same
    findings with and without it; the number of rows noted"""
    with open(path, encoding='utf-8') as f:
        lines = f.read().split('\n')
    n = 0
    for i, line in enumerate(lines):
        if line and not line.startswith('#') and line.count('\t') == 2:
            if n % 2 == 0:
                lines[i] = line + '\t# DESIGN 1042: a note of the test'
            n += 1
    with open(path, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines))
    return (n + 1) // 2


def run(root, cdb, tool, *extra):
    out = os.path.join(root, 'out.json')
    if os.path.exists(out):
        os.remove(out)
    cmd = [sys.executable, '-I', DRIVER, '--root', root, '--cdb', cdb, '--all-units', '--tool', tool,
           '--baseline', os.path.join(root, 'baseline.txt'), '--json', out, '-j', str(JOBS)] + list(extra)
    r = subprocess.run(cmd, capture_output=True, text=True)
    rows = []
    if os.path.exists(out):
        with open(out) as f:
            rows = json.load(f)
    return r.returncode, r.stdout + r.stderr, rows


def unit_walks(root, cdb, tool, unit):
    """The walks of V8-V10 parameters the tool made in one unit (its {"walks": N} line), run as the driver runs it."""
    spec = importlib.util.spec_from_file_location('rules_lint_driver', DRIVER)
    driver = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(driver)
    with open(os.path.join(cdb, 'compile_commands.json')) as f:
        entries = [e for e in json.load(f) if e['file'] == unit]
    one = os.path.join(root, 'cdb-walks')
    os.makedirs(one, exist_ok=True)
    with open(os.path.join(one, 'compile_commands.json'), 'w') as f:
        json.dump(entries, f)
    r = subprocess.run([tool, '-p', one, '--root=' + root] + ['--extra-arg=' + a for a in driver.tool_args()] +
                       [unit], capture_output=True, text=True, timeout=600)
    shutil.rmtree(one, ignore_errors=True)
    m = re.search(r'^\{"walks":(\d+)\}$', r.stdout, re.M)
    return int(m.group(1)) if m else None


def edit(path, change):
    with open(path, encoding='utf-8') as f:
        text = f.read()
    with open(path, 'w', encoding='utf-8') as f:
        f.write(change(text))


def git(root, *args):
    r = subprocess.run(['git', '-C', root, '-c', 'user.name=rules-lint-test', '-c', 'user.email=test@localhost',
                        '-c', 'commit.gpgsign=false', '-c', 'core.hooksPath=/dev/null'] + list(args),
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError('git %s: %s' % (' '.join(args), r.stderr))
    return r.stdout.strip()


def snapshot(*dirs):
    """Every file under the directories (but .git) with its size and time, and its bytes for a small file."""
    out = {}
    for top in dirs:
        for d, subdirs, files in os.walk(top):
            subdirs[:] = [s for s in subdirs if s != '.git']
            for name in files:
                p = os.path.join(d, name)
                st = os.stat(p)
                out[p] = (st.st_size, st.st_mtime_ns)
    return out


def write_deps(entries, build):
    """The dependency file of every unit, <build>/<object>.d, made by the compiler's preprocessor (-M), as a build
    with the Unix Makefiles generator leaves it."""
    for e in entries:
        args = [x for x in e['arguments'] if x != '-c']
        i = args.index('-o')
        del args[i:i + 2]
        d = os.path.join(build, e['output'] + '.d')
        os.makedirs(os.path.dirname(d), exist_ok=True)
        r = subprocess.run(args + ['-M', '-MF', d, '-MT', e['output']], cwd=e['directory'], capture_output=True,
                           text=True)
        if r.returncode != 0:
            raise RuntimeError('the dependency file of %s: %s' % (e['file'], r.stderr))


def write_ninja_deps(entries, build):
    """A Ninja build of the units' dependency files alone, so that Ninja keeps their prerequisites in its log
    (.ninja_deps) and deletes the files, as it does in a CMake build; False when there is no ninja."""
    ninja = shutil.which('ninja')
    if not ninja:
        return False
    os.makedirs(build, exist_ok=True)
    lines = ['rule deps', '  command = $args -M -MF $out.d -MT $out && touch $out', '  depfile = $out.d',
             '  deps = gcc', '']
    for e in entries:
        args = [x for x in e['arguments'] if x != '-c']
        i = args.index('-o')
        del args[i:i + 2]
        lines.append('build %s: deps %s' % (e['output'], e['file']))
        lines.append('  args = ' + ' '.join(args))
    with open(os.path.join(build, 'build.ninja'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    r = subprocess.run([ninja, '-C', build], capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError('ninja: ' + r.stdout + r.stderr)
    return True


def changed_cases(scratch, tool):
    """--changed (DESIGN 746) over a scratch git repository holding a copy of the fixtures and one unit more,
    src/fixture/uses_api.cxx, the only unit of the module that owns sgcl/fixture/api.hxx (src/api.cxx, which
    includes it too, lies outside the module)."""
    top = os.path.join(scratch, 'changed')
    root = os.path.join(top, 'tree')
    shutil.copytree(FIXTURES, root)
    os.makedirs(os.path.join(root, 'src', 'fixture'))
    with open(os.path.join(root, 'src', 'fixture', 'uses_api.cxx'), 'w') as f:
        f.write('// a unit of the module fixture, which owns sgcl/fixture/api.hxx\n'
                '#include "../../sgcl/fixture/api.hxx"\n')
    cdb = os.path.join(top, 'cdb')
    entries = []
    for d, _, files in os.walk(root):
        for name in sorted(files):
            if name.endswith('.cxx'):
                f = os.path.join(d, name)
                rel = os.path.relpath(f, root)
                std = '-std=gnu++23' if name.endswith('23.cxx') else '-std=gnu++20'
                entries.append({'directory': cdb, 'file': f, 'output': 'obj/' + rel + '.o',
                                'arguments': ['c++', std, '-O3', '-DNDEBUG', '-I' + TREE, '-c', f, '-o',
                                              'obj/' + rel + '.o']})
    os.makedirs(cdb)
    with open(os.path.join(cdb, 'compile_commands.json'), 'w') as f:
        json.dump(entries, f)
    deps = os.path.join(top, 'build-make')
    write_deps(entries, deps)
    empty = os.path.join(top, 'build-empty')
    os.makedirs(empty)
    baseline = os.path.join(top, 'baseline.txt')
    git(root, 'init', '-q')
    git(root, 'add', '-A')
    git(root, 'commit', '-q', '-m', 'base')

    def lint(*extra):
        out = os.path.join(top, 'out.json')
        if os.path.exists(out):
            os.remove(out)
        cmd = [sys.executable, '-I', DRIVER, '--root', root, '--cdb', cdb, '--all-units', '--tool', tool,
               '--baseline', baseline, '-j', str(JOBS)] + list(extra)
        r = subprocess.run(cmd, capture_output=True, text=True)
        rows = []
        if os.path.exists(out):
            with open(out) as f:
                rows = json.load(f)
            os.remove(out)
        return r.returncode, r.stdout + r.stderr, rows

    def changed(base, build, *extra):
        before = snapshot(root, deps, empty, cdb)
        with open(baseline, 'rb') as f:
            frozen = f.read()
        code, text, rows = lint('--changed', base, '--build', build, '--json', os.path.join(top, 'out.json'),
                                *extra)
        with open(baseline, 'rb') as f:
            check(f.read() == frozen, '--changed leaves the baseline as it was\n' + text)
        check(snapshot(root, deps, empty, cdb) == before, '--changed writes nothing in the tree or the build\n' + text)
        units = re.search(r'^rules_lint: (\d+) units \(', text, re.M)
        return code, text, rows, int(units.group(1)) if units else 0

    code, text, _ = lint('--update-baseline')
    check(code == 0, 'the baseline of the changed cases is written (exit %d)\n%s' % (code, text))
    base = git(root, 'rev-parse', 'HEAD')

    # 8. a changed source unit is read, an unchanged one is not; committed changes count
    bytes_cxx = os.path.join(root, 'src', 'bytes.cxx')
    edit(bytes_cxx, lambda t: t + '// changed\n')
    git(root, 'commit', '-q', '-am', 'a change of a source')
    code, text, rows, units = changed(base, deps)
    files = {r['file'] for r in rows}
    check(code == 0 and units == 1 and 'src/bytes.cxx' in files and 'sgcl/fixture/api.hxx' not in files,
          'a changed source alone is read (exit %d, %d units, files %s)\n%s' % (code, units, sorted(files), text))
    check(re.search(r'^%s:\d+: warning: rules-lint B1 .*\[baselined\]' % re.escape(bytes_cxx), text, re.M)
          and ': error:' not in text, 'a baselined finding of a changed unit is a warning\n' + text)
    print('8. a changed source: exit %d, %d unit' % (code, units))

    # 9. a new finding in a changed unit (uncommitted) is an error
    base = git(root, 'rev-parse', 'HEAD')
    added = '    std::memmove(from == to ? to : to + 1, to, n);'
    edit(bytes_cxx, lambda t: t.replace('    fixture_secure_zero(to, n);', '    fixture_secure_zero(to, n);\n' + added))
    with open(bytes_cxx) as f:
        line = f.read().split('\n').index(added) + 1
    code, text, rows, units = changed(base, deps)
    check(code == 1 and units == 1 and re.search(r'^%s:%d: error: rules-lint B1 ' % (re.escape(bytes_cxx), line),
                                                 text, re.M),
          'a new finding of a changed unit exits 1 with an error at its line (exit %d)\n%s' % (code, text))
    check(re.search(r'^%s:\d+: warning: rules-lint B1 ' % re.escape(bytes_cxx), text, re.M),
          'the baselined findings beside it stay warnings\n' + text)
    edit(bytes_cxx, lambda t: t.replace('\n' + added, ''))
    print('9. a new finding: exit %d' % code)

    # 10. a changed header selects the units whose dependency files name it
    api = os.path.join(root, 'sgcl', 'fixture', 'api.hxx')
    edit(api, lambda t: t + '// changed\n')
    code, text, rows, units = changed(base, deps)
    files = {r['file'] for r in rows}
    check(code == 0 and units == 2 and 'dependency files (.d)' in text and 'sgcl/fixture/api.hxx' in files
          and 'src/bytes.cxx' not in files,
          'a changed header selects src/api.cxx and src/fixture/uses_api.cxx by their .d (exit %d, %d units)\n%s' % (
              code, units, text))
    print('10. a changed header by its .d: exit %d, %d units' % (code, units))

    # 11. a build with no dependency information: the units of the module that owns the header, announced
    code, text, rows, units = changed(base, empty)
    check(code == 0 and units == 1 and 'no dependency information' in text and '(fixture)' in text,
          'without dependency files the module fallback reads src/fixture/uses_api.cxx alone (exit %d, %d units)\n%s'
          % (code, units, text))
    print('11. the module fallback: exit %d, %d unit' % (code, units))

    # 12. a unit without its dependency file is chosen by module beside the units the others name
    partial = os.path.join(top, 'build-partial')
    shutil.copytree(deps, partial)
    os.remove(os.path.join(partial, 'obj', 'src', 'fixture', 'uses_api.cxx.o.d'))
    code, text, rows, units = changed(base, partial)
    check(code == 0 and units == 2 and 'headers by %d dependency files (.d)' % (len(entries) - 1) in text
          and 'have no dependency information in the build: by module (fixture), 1 of them' in text,
          'units without a .d go by module, the others by their .d (exit %d, %d units)\n%s' % (code, units, text))
    print('12. a build with some dependency files: exit %d, %d units' % (code, units))

    # 13. Ninja's dependency log in place of the files
    ninja_build = os.path.join(top, 'build-ninja')
    if write_ninja_deps(entries, ninja_build):
        code, text, rows, units = changed(base, ninja_build)
        check(code == 0 and units == 2 and '.ninja_deps' in text,
              'a changed header selects its units by Ninja\'s log (exit %d, %d units)\n%s' % (code, units, text))
        print('13. a changed header by .ninja_deps: exit %d, %d units' % (code, units))
    else:
        skipped.append('13 (no ninja on PATH)')
        print('13. SKIP: no ninja on PATH, the case of .ninja_deps not run')

    # 14. nothing to read, and the baseline never written
    edit(api, lambda t: t[:-len('// changed\n')])
    code, text, rows, units = changed(base, deps)
    check(code == 0 and 'no unit to read' in text, 'no changed unit reads nothing (exit %d)\n%s' % (code, text))
    with open(baseline, 'rb') as f:
        frozen = f.read()
    code, text, _ = lint('--changed', base, '--update-baseline')
    with open(baseline, 'rb') as f:
        check(code == 2 and f.read() == frozen, '--changed with --update-baseline is refused (exit %d)\n%s' % (
            code, text))
    print('14. nothing changed, --update-baseline refused: checked')

    # 15. a deleted unit selects nothing (before the fix it went by module as a header: src/fixture/uses_api.cxx)
    gone = os.path.join(root, 'src', 'fixture', 'gone.cxx')
    with open(gone, 'w') as f:
        f.write('// a unit of the module fixture that case 15 deletes\n#include "../../sgcl/fixture/api.hxx"\n')
    git(root, 'add', 'src/fixture/gone.cxx')
    git(root, 'commit', '-q', '-m', 'a unit to delete')
    base = git(root, 'rev-parse', 'HEAD')
    git(root, 'rm', '-q', 'src/fixture/gone.cxx')
    code, text, rows, units = changed(base, empty)
    check(code == 0 and units == 0 and 'no unit to read' in text and ' 0 headers, 1 deleted,' in text
          and 'src/fixture/gone.cxx: deleted, selects nothing' in text,
          'a deleted unit selects nothing, announced (exit %d, %d units)\n%s' % (code, units, text))
    git(root, 'commit', '-q', '-m', 'the unit deleted')
    print('15. a deleted unit: exit %d, %d units' % (code, units))

    # 16. a .cxx that is no unit of the compile database selects nothing
    base = git(root, 'rev-parse', 'HEAD')
    stray = os.path.join(root, 'src', 'fixture', 'harness.cxx')
    with open(stray, 'w') as f:
        f.write('// a source the tree does not compile (a fuzz harness, say)\n#include "../../sgcl/fixture/api.hxx"\n')
    code, text, rows, units = changed(base, empty)
    check(code == 0 and units == 0 and 'no unit to read' in text
          and ' 0 headers, 0 deleted, 1 sources of no unit,' in text
          and 'src/fixture/harness.cxx: the source of no unit of the compile database, selects nothing' in text,
          'a source of no unit selects nothing, announced (exit %d, %d units)\n%s' % (code, units, text))
    os.remove(stray)
    print('16. a source of no unit: exit %d, %d units' % (code, units))

    # 17. the warnings of the headers a changed unit includes are withheld, its own printed; --all-warnings prints all
    maker = os.path.join(root, 'sgcl', 'core', 'detail', 'maker.h')
    edit(bytes_cxx, lambda t: t + '// changed\n')
    code, text, rows, units = changed(base, deps)
    warned = [r for r in rows if r['code'] in GATE and r['state'] in ('baselined', 'marked')]
    own = sum(1 for r in warned if r['file'] == 'src/bytes.cxx')
    other = len(warned) - own
    shown = re.search(r'\(warnings: (\d+) printed, (\d+) withheld outside the changed files', text)
    check(code == 0 and units == 1 and own > 0 and other > 0 and shown and int(shown.group(1)) == own
          and int(shown.group(2)) == other and len(re.findall(r': warning: rules-lint ', text)) == own
          and re.search(r'^%s:\d+: warning: rules-lint B1 .*\[baselined\]' % re.escape(bytes_cxx), text, re.M)
          and not re.search(r'^%s:16: warning: ' % re.escape(maker), text, re.M),
          'the warnings of the included headers withheld and counted, the changed file\'s own printed '
          '(exit %d, %d units, %d own, %d other)\n%s' % (code, units, own, other, text))
    code, text, rows, units = changed(base, deps, '--all-warnings')
    check(code == 0 and units == 1 and '(warnings: %d printed, 0 withheld)' % (own + other) in text
          and len(re.findall(r': warning: rules-lint ', text)) == own + other
          and re.search(r'^%s:16: warning: rules-lint B1 .*\[baselined\]' % re.escape(maker), text, re.M),
          '--all-warnings prints every warning of the unit (exit %d)\n%s' % (code, text))
    edit(bytes_cxx, lambda t: t[:-len('// changed\n')])
    print('17. warnings of unchanged files: %d withheld, %d printed; with --all-warnings %d' % (
        other, own, own + other))


def memo_cases(scratch, tool):
    """--memo (DESIGN 1341): cases 32-35 over three units of a copy of the fixtures."""
    top = os.path.join(scratch, 'memo')
    root = os.path.join(top, 'tree')
    shutil.copytree(FIXTURES, root)
    header = os.path.join(root, 'sgcl', 'fixture', 'two.hxx')
    line = '            _core.arm(tracked_ptr<void>(self.lock()), now);'
    edit(header, lambda t: t.replace(line, line + '  // rules-lint: ok the memo case: a mark on a joined row', 1))
    cdb = os.path.join(top, 'cdb')
    os.makedirs(cdb)
    entries = []
    for rel in ('src/two.cxx', 'src/two_user.cxx', 'src/bytes.cxx'):
        f = os.path.join(root, rel)
        entries.append({'directory': root, 'file': f,
                        'arguments': ['c++', '-std=gnu++20', '-O3', '-DNDEBUG', '-I' + TREE, '-c', f, '-o', f + '.o']})
    with open(os.path.join(cdb, 'compile_commands.json'), 'w') as f:
        json.dump(entries, f)
    memo = os.path.join(top, 'memo')

    def lint(*extra):
        out = os.path.join(top, 'out.json')
        if os.path.exists(out):
            os.remove(out)
        cmd = [sys.executable, '-I', DRIVER, '--root', root, '--cdb', cdb, '--all-units', '--tool', tool,
               '--baseline', os.path.join(top, 'baseline.txt'), '--json', out, '-j', str(JOBS)] + list(extra)
        r = subprocess.run(cmd, capture_output=True, text=True)
        data = b''
        if os.path.exists(out):
            with open(out, 'rb') as f:
                data = f.read()
        text = r.stdout + r.stderr
        m = re.search(r'^rules_lint: memo \S+: (\d+) hits, (\d+) misses, (\d+) not memoized, (\d+) stored', text, re.M)
        # the report without the lines that differ by nature: the memo's own and the times
        report = '\n'.join(re.sub(r' in \d+ s', '', l) for l in text.split('\n') if not l.startswith('rules_lint: memo '))
        return r.returncode, data, report, tuple(int(x) for x in m.groups()) if m else None, text

    def stale(text):
        return 'sgcl/fixture/two.hxx:%d: a rules-lint mark with no finding' % joined_line in text

    with open(header, encoding='utf-8') as f:
        joined_line = [i for i, l in enumerate(f.read().split('\n'), 1)
                       if l.startswith(line + '  // rules-lint: ok the memo case')][0]

    # 32. empty and full memo against no memo
    plain = lint()
    check(plain[0] == 1 and plain[1] and not stale(plain[4]),
          'the memo cases\' run without the memo: exit 1 (no baseline), the joined R3 row marked (exit %d)\n%s' % (
              plain[0], plain[4]))
    empty = lint('--memo', memo)
    full = lint('--memo', memo)
    for name, run_ in (('an empty', empty), ('the full', full)):
        check(run_[:3] == plain[:3], '32. a run with %s memo gives the run without it byte for byte (exit %d/%d)\n%s' % (
            name, run_[0], plain[0], run_[4]))
    check(empty[3] == (0, 3, 0, 3) and full[3] == (3, 0, 0, 0),
          '32. the empty memo runs and stores the three units, the full one runs none: %s, %s' % (empty[3], full[3]))
    # a unit's output is kept with its lines in one order, the order its parse reads them in: the tool prints some in
    # the order of pointers, which differs from run to run, so an output as printed is no function of its inputs
    stored = []
    for d, _, files in os.walk(memo):
        for name in files:
            if name.endswith('.memo'):
                with open(os.path.join(d, name), 'rb') as f:
                    stored.append(json.loads(zlib.decompress(f.read()))['out'])
    check(len(stored) == 3 and all(o.splitlines() == sorted(o.splitlines()) and o.count('\n') > 10 for o in stored),
          '32. every stored output keeps its lines sorted (%d outputs)' % len(stored))
    print('32. --memo: empty %s, full %s (hits, misses, not memoized, stored), equal to the run without it' % (
        empty[3], full[3]))

    # 33. the body that joins the R3 row changes in another unit than the row's
    two = os.path.join(root, 'src', 'two.cxx')
    edit(two, lambda t: t.replace('        timer = async::detail::add_timer(time_point(time_point::duration(now)), keep, '
                                  '&two_fire);', '        (void)keep;\n        (void)now;', 1))
    after = lint('--memo', memo)
    plain = lint()
    check(after[:3] == plain[:3], '33. after a change of arm\'s body the memo run gives the run without it (exit %d/%d)'
          '\n%s\n----\n%s' % (after[0], plain[0], after[4], plain[4]))
    check(after[3] == (2, 1, 0, 1), '33. only src/two.cxx is run again: %s' % (after[3],))
    check(stale(after[4]) and stale(plain[4]),
          '33. the mark on the joined row is reported without its finding, with the memo and without\n' + after[4])
    print('33. a body joined across units changed: %s, the mark left alone reported' % (after[3],))

    # 34. altered entries (four: the three units' and the one the old body of arm left)
    altered = 0
    for d, _, files in os.walk(memo):
        for name in files:
            if name.endswith('.memo'):  # every entry, the one left by the old arm's body too
                p = os.path.join(d, name)
                with open(p, 'rb') as f:
                    value = json.loads(zlib.decompress(f.read()))
                value['out'] += '{"managed": "sgcl::fixture::an_altered_entry"}\n'
                with open(p, 'wb') as f:
                    f.write(zlib.compress(json.dumps(value).encode()))
                altered += 1
    code, _, _, _, text = lint('--memo', memo, '--memo-verify', '10')
    left = sum(1 for d, _, files in os.walk(memo) for n in files if n.endswith('.memo'))
    check(altered == 4 and code == 2 and 'differ from the memo' in text and left == 0,
          '34. --memo-verify finds the altered entry, drops the memo and exits 2 (exit %d, %d entries left)\n%s' % (
              code, left, text))
    print('34. an altered entry: exit %d, %d entries left' % (code, left))

    # 35. bad calls
    codes = [lint('--memo-verify', '2')[0], lint('--memo', memo, '--memo-verify', '-1')[0]]
    other = os.path.join(top, 'other')
    os.makedirs(other)
    with open(os.path.join(other, 'keep.txt'), 'w') as f:
        f.write('a file of the program\n')
    codes.append(lint('--memo', other)[0])
    check(codes == [2, 2, 2], '35. --memo-verify without --memo, below 0, and a foreign --memo directory exit 2: %s'
          % codes)
    print('35. bad calls: exit %s' % codes)


def sim_cases(scratch, tool):
    """The variant of SGCL_SIMULATION (DESIGN 806) over a scratch git repository holding the fixtures of
    tests/tools/rules_lint/sim_fixtures, each unit compiled twice, without the macro (listed first, as the library
    is before sgcl_sim) and with -DSGCL_SIMULATION=1, and the dependency files of the plain units alone (a build
    without SGCL_BUILD_SIMULATION)."""
    top = os.path.join(scratch, 'sim')
    root = os.path.join(top, 'tree')
    shutil.copytree(SIM_FIXTURES, root)
    cdb = os.path.join(top, 'cdb')
    plain, sim = [], []
    for module, name in (('fixture', 'sim.cxx'), ('fixture', 'plain.cxx'), ('other', 'user.cxx')):
        f = os.path.join(root, 'src', module, name)
        for variant, defines, into in (('plain', [], plain), ('sim', ['-DSGCL_SIMULATION=1'], sim)):
            out = 'obj/%s/src/%s/%s.o' % (variant, module, name)
            into.append({'directory': cdb, 'file': f, 'output': out,
                         'arguments': ['c++', '-std=gnu++20', '-O3', '-DNDEBUG'] + defines
                         + ['-I' + TREE, '-c', f, '-o', out]})
    os.makedirs(cdb)
    with open(os.path.join(cdb, 'compile_commands.json'), 'w') as f:
        json.dump(plain + sim, f)
    deps = os.path.join(top, 'build-plain')
    write_deps(plain, deps)
    baseline = os.path.join(top, 'baseline.txt')
    git(root, 'init', '-q')
    git(root, 'add', '-A')
    git(root, 'commit', '-q', '-m', 'base')
    header = os.path.join(root, 'sgcl', 'fixture', 'sim.hxx')
    with open(header) as f:
        lines = f.read().split('\n')
    at = {name: lines.index('    void %s(std::string_view text);' % name) + 1
          for name in ('both', 'simulated', 'plain')}

    def lint(*extra):
        out = os.path.join(top, 'out.json')
        if os.path.exists(out):
            os.remove(out)
        cmd = [sys.executable, '-I', DRIVER, '--root', root, '--cdb', cdb, '--all-units', '--tool', tool,
               '--baseline', baseline, '--json', out, '-j', str(JOBS)] + list(extra)
        r = subprocess.run(cmd, capture_output=True, text=True)
        rows = []
        if os.path.exists(out):
            with open(out) as f:
                rows = json.load(f)
        units = re.search(r'^rules_lint: (\d+) units \(', r.stdout, re.M)
        return r.returncode, r.stdout + r.stderr, rows, int(units.group(1)) if units else 0

    def of(rows, rel, line):
        return [r for r in rows if r['file'] == rel and r['line'] == line and r['code'] == 'S1']

    # 24. a finding under SGCL_SIMULATION alone is reported, and says so; one of both variants is reported once; a
    # unit whose files do not name the macro is read once, its finding standing for both variants
    code, text, rows, units = lint()
    hxx = 'sgcl/fixture/sim.hxx'
    both, simulated, plain_only = of(rows, hxx, at['both']), of(rows, hxx, at['simulated']), of(rows, hxx, at['plain'])
    unchanged = [r for r in rows if r['file'] == 'sgcl/fixture/plain.hxx' and r['code'] == 'S1']
    check(code == 1 and units == 5 and 'SGCL_SIMULATION: 2 units read, 1 left out' in text,
          '24. the sim units of sim.cxx and user.cxx read, that of plain.cxx left out (exit %d, %d units)\n%s'
          % (code, units, text))
    check(len(simulated) == 1 and simulated[0]['state'] == 'NEW' and simulated[0].get('variants') == ['sim']
          and re.search(r'^  %s:%d: \[NEW\] \(only under SGCL_SIMULATION\) ' % (re.escape(hxx), at['simulated']),
                        text, re.M),
          '24. the finding under SGCL_SIMULATION alone is reported with its variant: %s\n%s' % (simulated, text))
    check(len(both) == 1 and both[0].get('variants') == ['plain', 'sim']
          and re.search(r'^  %s:%d: \[NEW\] fn param ' % (re.escape(hxx), at['both']), text, re.M),
          '24. the finding of both variants is reported once, without a variant: %s' % both)
    check(len(plain_only) == 1 and plain_only[0].get('variants') == ['plain']
          and re.search(r'^  %s:%d: \[NEW\] \(only without SGCL_SIMULATION\) ' % (re.escape(hxx), at['plain']),
                        text, re.M),
          '24. the finding without SGCL_SIMULATION alone says so: %s' % plain_only)
    check(len(unchanged) == 1 and unchanged[0].get('variants') == ['plain', 'sim'],
          '24. the finding of a unit whose twin is left out stands for both variants: %s' % unchanged)
    print('24. variants: exit %d, %d units, %d findings' % (code, units, len(rows)))

    # 25. a baseline row only the variant of SGCL_SIMULATION reaches is written, neither stale nor deleted
    code, text, rows, units = lint('--update-baseline')
    with open(baseline) as f:
        frozen = f.read()
    row = 'S1\t%s\tvoid simulated(std::string_view text);' % hxx
    check(code == 0 and row in frozen.split('\n'), '25. the row of SGCL_SIMULATION is in the baseline (exit %d)\n%s\n%s'
          % (code, frozen, text))
    code, text, rows, units = lint()
    check(code == 0 and 'nothing any more' not in text and of(rows, hxx, at['simulated'])
          and of(rows, hxx, at['simulated'])[0]['state'] == 'baselined',
          '25. the row of SGCL_SIMULATION is baselined, not stale (exit %d)\n%s' % (code, text))
    code, text, rows, units = lint('--update-baseline')
    with open(baseline) as f:
        check(code == 0 and f.read() == frozen, '25. --update-baseline keeps the row (exit %d)\n%s' % (code, text))
    print('25. the baseline row of SGCL_SIMULATION: kept')

    # 26. --changed: a changed header selects the unit and its twin of SGCL_SIMULATION, which the build never
    # compiled and which is chosen by its #include lines; the unit of the variant that does not include it is not
    base = git(root, 'rev-parse', 'HEAD')
    edit(header, lambda t: t + '// changed\n')
    code, text, rows, units = lint('--changed', base, '--build', deps)
    shown = re.search(r'^%s:%d: warning: rules-lint S1 .*\[baselined\] \(only under SGCL_SIMULATION\): ' % (
        re.escape(header), at['simulated']), text, re.M)
    check(code == 0 and units == 2 and '2 units of SGCL_SIMULATION the build never compiled' in text
          and '1 of them include a changed header' in text and shown and '(1 unit, 1 unit SGCL_SIMULATION)' in text,
          '26. --changed reads the unit in both variants (exit %d, %d units)\n%s' % (code, units, text))
    edit(header, lambda t: t[:-len('// changed\n')])
    print('26. --changed, a header: exit %d, %d units' % (code, units))

    # 27. --changed: a header only the branches of SGCL_SIMULATION include is named by no twin: every unit of
    # SGCL_SIMULATION whose #include lines reach it is read, that of its module and that of another (src/other), which
    # the tool of 3439fe807 left out (it borrowed its twin's dependency information, which does not name the header)
    only = os.path.join(root, 'sgcl', 'fixture', 'sim_only.hxx')
    edit(only, lambda t: t + '// changed\n')
    code, text, rows, units = lint('--changed', base, '--build', deps)
    check(code == 0 and units == 2 and '(2 unit SGCL_SIMULATION)' in text
          and 'sgcl/fixture/sim_only.hxx: no unit of the build includes it' in text
          and '2 of them include a changed header' in text
          and any(r['file'] == 'sgcl/fixture/sim_only.hxx' for r in rows),
          '27. a header of the branches of SGCL_SIMULATION selects the sim units that include it, of its module and '
          'of another (exit %d, %d units)\n%s' % (code, units, text))
    edit(only, lambda t: t[:-len('// changed\n')])
    print('27. --changed, a header of SGCL_SIMULATION alone: exit %d, %d units' % (code, units))

    # 28. a mark with no finding: in the #else of SGCL_SIMULATION (read by the plain units, skipped by the variant's)
    # it fails the whole tree as it did before the variant was read (the tool of 3439fe807 excused it: it pooled the
    # skipped lines of both variants); in the branch of the macro of a file whose #else the variant's units skipped,
    # it fails too; in a branch no unit compiles it is excused
    dead = {'plain': '    inline int plain_value() { return 2; }  // rules-lint: ok a dead mark of the #else',
            'simulated': '    inline int simulated_value() { return 1; }  // rules-lint: ok a dead mark of the branch',
            'windows': '    inline int windows_value() { return 3; }  // rules-lint: ok a branch no unit compiles'}
    with open(header) as f:
        kept = f.read()
    edit(header, lambda t: t.replace('    void simulated(std::string_view text);\n',
                                     '    void simulated(std::string_view text);\n' + dead['simulated'] + '\n', 1)
         .replace('    void plain(std::string_view text);\n',
                  '    void plain(std::string_view text);\n' + dead['plain'] + '\n', 1)
         .replace('#endif\n}\n', '#endif\n#if defined(_WIN32)\n' + dead['windows'] + '\n#endif\n}\n', 1))
    with open(header) as f:
        lines = f.read().split('\n')
    at_dead = {k: lines.index(v) + 1 for k, v in dead.items()}
    code, text, rows, units = lint()
    reported = {k: re.search(r'^  %s:%d: a rules-lint mark with no finding on its line' % (re.escape(hxx), n), text,
                             re.M) is not None for k, n in at_dead.items()}
    check(code == 1 and reported == {'plain': True, 'simulated': True, 'windows': False},
          '28. the dead marks of both branches of SGCL_SIMULATION fail the run, the one of _WIN32 not (exit %d, %s)\n%s'
          % (code, reported, text))
    with open(header, 'w') as f:
        f.write(kept)
    print('28. dead marks under SGCL_SIMULATION: exit %d, %s' % (code, reported))


def titles():
    """The titles the driver prints per code (GATE and INFO of tools/rules_lint.py)."""
    import importlib.util
    sys.dont_write_bytecode = True  # no tools/__pycache__ in the tree
    spec = importlib.util.spec_from_file_location('sgcl_rules_lint_driver', DRIVER)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return dict(module.GATE, **module.INFO)


def plugin_compiler():
    """Homebrew's clang++ with the flags of tools/brew_clang.cmake: the SDK's libc++ headers, as the agents' builds
    compile; None when there is no such compiler."""
    clang = os.path.join(LLVM, 'bin', 'clang++')
    if not os.access(clang, os.X_OK):
        return None
    flags = []
    if shutil.which('xcrun'):
        r = subprocess.run(['xcrun', '--show-sdk-path'], capture_output=True, text=True)
        if r.returncode == 0 and r.stdout.strip():
            sdk = r.stdout.strip()
            flags = ['-nostdinc++', '-isystem', sdk + '/usr/include/c++/v1', '-isysroot', sdk]
    return [clang] + flags


def plugin_cases(scratch, tool, plugin):
    """The plugin (DESIGN 751) over a copy of the fixtures: the same findings as the tool, as diagnostics."""
    top = os.path.join(scratch, 'plugin')
    root = os.path.join(top, 'tree')
    shutil.copytree(FIXTURES, root)
    cdb, _ = write_cdb(root)
    with open(os.path.join(cdb, 'compile_commands.json')) as f:
        entries = json.load(f)
    objects = os.path.join(top, 'obj')
    os.makedirs(objects)
    compiler = plugin_compiler()
    baseline = os.path.join(root, 'baseline.txt')
    names = titles()

    def compile_unit(entry, *plugin_args, extra=()):
        """One unit with the plugin: (exit status, stderr, the object written or not)."""
        args = list(entry['arguments'])
        obj = os.path.join(objects, os.path.relpath(entry['file'], root).replace('/', '_') + '.o')
        if os.path.exists(obj):
            os.remove(obj)
        i = args.index('-o')
        args[i + 1] = obj
        cmd = compiler + args[1:] + list(extra) + ['-fplugin=' + plugin, PLUGIN_ARG + 'root=' + root] + \
            [PLUGIN_ARG + a for a in plugin_args]
        r = subprocess.run(cmd, cwd=entry['directory'], capture_output=True, text=True)
        return r.returncode, r.stderr, os.path.exists(obj)

    def diagnostics(text, cwd=None):
        """{(file, line, code): (level, state, title)} of the rules-lint diagnostics in a compiler's output; a
        file named relative to the compile's directory cwd is resolved against it."""
        out = {}
        for m in DIAGNOSTIC.finditer(text):
            rel = os.path.relpath(os.path.normpath(os.path.join(cwd or root, m.group('file'))), root)
            out[(rel, int(m.group('line')), m.group('code'))] = (m.group('level'), m.group('state'), m.group('title'))
        return out

    def compile_all(*plugin_args, extra=None):
        """Every unit: the diagnostics of all, and per unit (exit status, an object written); extra(entry) gives a
        unit's further compiler arguments."""
        found, status = {}, {}
        for e in entries:
            code, text, obj = compile_unit(e, *plugin_args, extra=extra(e) if extra else ())
            status[os.path.relpath(e['file'], root)] = (code, obj, text)
            for k, v in diagnostics(text).items():
                check(k not in found or found[k] == v, 'one diagnostic per finding across the units: %s' % (k,))
                found[k] = v
        return found, status

    # 18. the tool's findings, as diagnostics, with no baseline (all-warnings, so that a marked finding of a header
    # shows too: K1 lives in public headers alone; the withholding of a header's warnings is case 21's)
    code, text, rows = run(root, cdb, tool)
    check(code == 1 and 'unit failed' not in text, 'the tool reads the plugin cases\' tree (exit %d)\n%s' % (code, text))
    level_of = {'NEW': ('error', None), 'marked': ('warning', 'marked'), 'info': ('remark', None),
                'road': ('remark', 'road')}
    # V8 and V9 (DESIGN 1031): the plugin gives each unit's own answer, from the bodies it holds, where the driver
    # gives one of all units (a template's instantiations may answer apart); a unit without the body says nothing,
    # so a line only such units reach (a body no unit holds, a template no unit instantiates) has no remark
    def merged(code):
        return 'V8|V9' if code in ('V8', 'V9') else code
    expected = {}
    for r in rows:
        if r['code'] in ('V8', 'V9') and r.get('weak') == '1':
            continue
        # H4 and H5 (DESIGN 1052) are the whole tree's: one unit cannot tell what the tests hold, the plugin gives none
        if r['code'] in ('H4', 'H5'):
            continue
        # R3 through a function of another unit (DESIGN 1076): the driver's, from two units; the plugin gives none
        if r['code'] == 'R3' and r.get('items') and all(i.get('via') for i in r['items']):
            continue
        # X3's second kind and G4's parameter no call of the unit gives (package 1084) are decided across units by
        # the driver; the plugin, one unit, gives neither
        if r['code'] == 'X3' and r.get('items') and all(i.get('kind') == 'a written field beside a read one'
                                                         for i in r['items']):
            continue
        if r['code'] == 'G4' and r.get('items') and all('no call of the unit gives' in i.get('why', '')
                                                         for i in r['items']):
            continue
        # E7 (package 1149) across units is the driver's, from every unit's summaries; the plugin gives the throws
        # past handlers of another type alone
        if r['code'] == 'E7' and r.get('kind') != 'a throw no handler catches':
            continue
        # U1 and G3 (package 1481) waiting for a body of another unit, or decided by the join: the driver's
        if r['code'] in ('U1', 'G3') and r.get('waits'):
            continue
        # W7 (package 1437) across units is the driver's, from every unit's summaries; the plugin gives the rows its
        # unit decides alone
        if r['code'] == 'W7' and r.get('items') and all(
                i.get('kind') == 'a call of a function of another unit that takes the member again' for i in r['items']):
            continue
        # W8 (package 1506) under a lock a destructor of another unit takes is the driver's, from every unit's
        # sweep_lock keys; the plugin gives the rows its unit decides alone
        if r['code'] == 'W8' and r.get('items') and all(
                i.get('kind') == 'a managed allocation under a lock a destructor of another unit takes' for i in r['items']):
            continue
        expected[(r['file'], r['line'], merged(r['code']))] = level_of[r['state']] + (
            None if r['code'] in ('V8', 'V9') else names[r['code']],)
    found, status = compile_all('info', 'all-warnings')
    found = {(f, n, merged(c)): v[:2] + (None if c in ('V8', 'V9') else v[2],) for (f, n, c), v in found.items()}
    for k in sorted(set(expected) | set(found)):
        check(expected.get(k) == found.get(k), '18. %s:%d %s: the tool gives %s, the plugin %s' % (
            k[0], k[1], k[2], expected.get(k, 'nothing'), found.get(k, 'nothing')))
    for unit, (rc, obj, text) in sorted(status.items()):
        failed = any(v[0] == 'error' for v in diagnostics(text).values())
        check((rc != 0 and not obj) if failed else (rc == 0 and obj),
              '18. %s: an error fails the compile and leaves no object (exit %d, object %s)\n%s' % (unit, rc, obj, text))
    # the same unit named relative to the compile's directory: the same diagnostics
    entry = dict([e for e in entries if e['file'].endswith('/src/bytes.cxx')][0])
    absolute = diagnostics(compile_unit(entry, 'info')[1])
    entry['arguments'] = [os.path.relpath(a, root) if a == entry['file'] else a for a in entry['arguments']]
    entry['directory'] = root
    relative = diagnostics(compile_unit(entry, 'info')[1], root)
    check(absolute == relative and len(absolute) > 5,
          '18. a unit named relative to the directory gives the diagnostics of the absolute name: %s against %s' % (
              sorted(relative), sorted(absolute)))
    # V3's fallback: a warning of the unit whose coroutine took it, no other unit's (DESIGN 918)
    noted = {u: len(re.findall(r'^\S+awaits\.cxx:\d+:\d+: warning: rules-lint: no control-flow graph of the coroutine '
                               r'fixture_fallback: ', t, re.M)) for u, (_, _, t) in status.items()}
    check(noted.get('src/awaits.cxx') == 1 and sum(noted.values()) == 1,
          '18. the plugin warns of the coroutine V3 read in the order of the source, once: %s' % noted)
    print('18. the plugin on %d units: %d diagnostics, the tool\'s %d findings; a relative source name: %d' % (
        len(entries), len(found), len(expected), len(relative)))

    # 19. the baseline: warnings (every one, the headers' included); a new finding an error of its unit alone
    code, text, _ = run(root, cdb, tool, '--update-baseline')
    check(code == 0, '19. the baseline of the plugin cases is written (exit %d)\n%s' % (code, text))
    noted = note_rows(baseline)
    check(noted > 0, '19. owner notes on the baseline\'s rows: %d' % noted)
    found, status = compile_all('baseline=' + baseline, 'all-warnings')
    gate = {k: v for k, v in expected.items() if v[0] == 'error'}
    # without `info` the plugin shows no information code, a marked one (H1 of handles.hxx) neither
    wanted = set(k for k, v in expected.items() if v[0] != 'remark' and k[2] in GATE)
    check(set(found) == wanted and all(v[0] == 'warning' and v[1] in ('baselined', 'marked') for v in found.values())
          and all(found[k] == ('warning', 'baselined', names[k[2]]) for k in gate),
          '19. with the baseline every gate finding is a warning [baselined] and nothing else is printed: not found '
          '%s, not wanted %s, not warnings %s' % (
              sorted(wanted - set(found)), sorted(set(found) - wanted),
              {k: v for k, v in found.items() if v[0] != 'warning' or (k in gate and v[1] != 'baselined')}))
    check(all(rc == 0 and obj for rc, obj, _ in status.values()),
          '19. every unit compiles with the baseline: %s' % {u: s[:2] for u, s in status.items() if s[0] or not s[1]})
    bytes_cxx = os.path.join(root, 'src', 'bytes.cxx')
    added = '    std::memmove(from == to ? to : to + 1, to, n);'
    edit(bytes_cxx, lambda t: t.replace('    fixture_secure_zero(to, n);', '    fixture_secure_zero(to, n);\n' + added))
    with open(bytes_cxx) as f:
        line = f.read().split('\n').index(added) + 1
    entry = [e for e in entries if e['file'] == bytes_cxx][0]
    rc, text, obj = compile_unit(entry, 'baseline=' + baseline)
    d = diagnostics(text)
    check(rc != 0 and not obj and d.get(('src/bytes.cxx', line, 'B1')) == ('error', None, names['B1'])
          and sum(1 for v in d.values() if v[0] == 'error') == 1
          and d.get(('src/bytes.cxx', 28, 'B1')) == ('warning', 'baselined', names['B1']),
          '19. a new finding is an error at its line, the frozen ones warnings (exit %d, object %s)\n%s' % (
              rc, obj, text))
    edit(bytes_cxx, lambda t: t.replace('\n' + added, ''))
    print('19. the baseline (%d rows with an owner note): %d warnings; a new finding: exit %d' % (
        noted, len(found), rc))

    # 20. a mark without a reason
    marks = os.path.join(root, 'src', 'marks.cxx')
    edit(marks, lambda t: t.replace('// rules-lint: ok a fixture of a mark on the comment line above',
                                    '// rules-lint: ok', 1))
    entry = [e for e in entries if e['file'] == marks][0]
    rc, text, obj = compile_unit(entry, 'baseline=' + baseline)
    check(rc != 0 and not obj
          and re.search(r'^%s:14:\d+: error: a rules-lint mark without a reason$' % re.escape(marks), text, re.M)
          and diagnostics(text).get(('src/marks.cxx', 15, 'B1')) == ('warning', 'marked', names['B1']),
          '20. a mark without a reason is an error at the mark\'s line (exit %d)\n%s' % (rc, text))
    edit(marks, lambda t: t.replace('    // rules-lint: ok\n',
                                    '    // rules-lint: ok a fixture of a mark on the comment line above\n', 1))
    print('20. a mark without a reason: exit %d' % rc)

    # 21. a header's frozen findings withheld, the unit's own printed; -all-warnings prints the header's
    entry = [e for e in entries if e['file'] == bytes_cxx][0]
    rc, text, obj = compile_unit(entry, 'baseline=' + baseline)
    d = diagnostics(text)
    check(rc == 0 and obj and ('sgcl/core/detail/maker.h', 16, 'B1') not in d
          and d.get(('src/bytes.cxx', 28, 'B1')) == ('warning', 'baselined', names['B1']) and len(d) == 6,
          '21. the header\'s warning withheld, the unit\'s six printed (exit %d, %d printed)\n%s' % (rc, len(d), text))
    rc, text, obj = compile_unit(entry, 'baseline=' + baseline, 'all-warnings')
    d = diagnostics(text)
    check(rc == 0 and obj and d.get(('sgcl/core/detail/maker.h', 16, 'B1')) == ('warning', 'baselined', names['B1'])
          and len(d) == 7, '21. -all-warnings prints the header\'s warning too (exit %d, %d printed)\n%s' % (
              rc, len(d), text))
    print('21. a header\'s warning withheld: 6 printed, with -all-warnings 7')

    # 29. the tree's headers as system headers (DESIGN 1285): CMake's precompiled header (cmake_pch.hxx) begins with
    # `#pragma clang system_header`, which makes every file it includes a system header of the compile; the plugin
    # judges a function of a system header outside the tree by its name, one of the tree by its body, so the
    # diagnostics of every unit compiled with a forced-include header that carries the pragma and includes the
    # unit's own headers (the fixture's and the tree's core headers) are those of its plain compile, the
    # information codes included (concat_keeper's V11 in sgcl/fixture/seven.hxx was lost before the fix)
    forced = os.path.join(top, 'forced')
    os.makedirs(forced)
    include_line = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]', re.M)

    def forced_header(entry):
        with open(entry['file']) as f:
            text = f.read()
        lines = ['#pragma clang system_header']
        for kind, name in include_line.findall(text):
            if kind == '"':
                lines.append('#include "%s"' % os.path.normpath(os.path.join(os.path.dirname(entry['file']), name)))
            else:
                lines.append('#include <%s>' % name)
        path = os.path.join(forced, os.path.relpath(entry['file'], root).replace('/', '_') + '.hxx')
        with open(path, 'w') as f:
            f.write('\n'.join(lines) + '\n')
        return ('-include', path)

    plain, _ = compile_all('info', 'all-warnings')
    system, _ = compile_all('info', 'all-warnings', extra=forced_header)
    missing = sorted(set(plain) - set(system))
    added = sorted(set(system) - set(plain))
    changed = sorted(k for k in set(plain) & set(system) if plain[k] != system[k])
    check(not missing and not added and not changed,
          '29. the tree\'s headers as system headers give the plain diagnostics: missing %s, added %s, changed %s' % (
              missing[:10], added[:10], changed[:10]))
    with open(os.path.join(root, 'sgcl', 'fixture', 'seven.hxx')) as f:
        keeper = [i + 1 for i, l in enumerate(f.read().split('\n')) if 'explicit concat_keeper(string name)' in l][0]
    check(('sgcl/fixture/seven.hxx', keeper, 'V11') in plain and ('sgcl/fixture/seven.hxx', keeper, 'V11') in system,
          '29. concat_keeper\'s V11 at sgcl/fixture/seven.hxx:%d, plain %s, under the pragma %s' % (
              keeper, ('sgcl/fixture/seven.hxx', keeper, 'V11') in plain, ('sgcl/fixture/seven.hxx', keeper, 'V11') in system))
    print('29. under a forced system-header include: %d diagnostics, the plain compile\'s %d' % (
        len(system), len(plain)))

    pch_cases(top, root, entries, compiler, plugin, baseline, forced_header, compile_unit)

    # 22. --plugin-path
    r = subprocess.run([sys.executable, '-I', DRIVER, '--plugin-path'], capture_output=True, text=True)
    check(r.returncode == 0 and r.stdout.strip() == plugin,
          '22. --plugin-path prints the plugin (exit %d): %s%s' % (r.returncode, r.stdout, r.stderr))
    empty = os.path.join(top, 'no-llvm')
    os.makedirs(empty)
    env = dict(os.environ, LLVM=empty)
    r = subprocess.run([sys.executable, '-I', DRIVER, '--plugin-path'], capture_output=True, text=True, env=env)
    check(r.returncode == 77 and 'no LLVM with LibTooling and libclang-cpp at ' + empty in r.stderr,
          '22. without an LLVM --plugin-path exits 77 with the message (exit %d): %s%s' % (
              r.returncode, r.stdout, r.stderr))
    print('22. --plugin-path: %s; without LLVM: exit %d' % (os.path.basename(plugin), r.returncode))

    # 23. build.sh is in the hash: a copy of the lint's directory given the plugin built finds it, and an edit of
    # its build.sh alone builds it anew (the configure's CMAKE_CONFIGURE_DEPENDS on build.sh then has an effect)
    copy = os.path.join(top, 'hash', 'tools', 'rules_lint')  # build.sh includes from the tree two levels up
    os.makedirs(copy)
    for name in ('rules_lint.cpp', 'baseline.h', 'build.sh'):
        shutil.copy(os.path.join(os.path.dirname(BUILD_SH), name), copy)
    out = os.path.join(copy, os.path.basename(plugin))
    shutil.copy(plugin, out)
    shutil.copy(plugin + '.hash', out + '.hash')

    def build_copy():
        r = subprocess.run(['sh', os.path.join(copy, 'build.sh'), '--plugin', out], capture_output=True, text=True)
        with open(out + '.hash') as f:
            return r, f.read().strip(), (os.stat(out).st_ino, os.stat(out).st_mtime_ns)

    r, before, made = build_copy()
    check(r.returncode == 0 and r.stdout.strip().split('\n')[-1] == out and before in plugin,
          '23. an unchanged build.sh finds the plugin built (exit %d, hash %s): %s%s' % (
              r.returncode, before, r.stdout, r.stderr))
    r, again, same = build_copy()
    check(r.returncode == 0 and again == before and same == made,
          '23. a second call builds nothing (exit %d): %s%s' % (r.returncode, r.stdout, r.stderr))
    with open(os.path.join(copy, 'build.sh'), 'a') as f:
        f.write('# a change of build.sh alone\n')
    r, after, remade = build_copy()
    check(r.returncode == 0 and after != before and remade != made,
          '23. an edited build.sh builds the plugin anew (exit %d, hash %s -> %s): %s%s' % (
              r.returncode, before, after, r.stdout, r.stderr))
    print('23. build.sh in the hash: unchanged %s kept, edited -> %s built' % (before, after))



def detail_rows(text, root, cwd=None):
    """{(file, line, code, level, state, detail)} of a compiler's output under -all-details, every detail of a row its
    own entry (a unit and the header's compile may merge a line's details apart); a mark without a reason and V3's
    fallback warning are rows too"""
    out = set()
    for m in DIAGNOSTIC.finditer(text):
        rel = os.path.relpath(os.path.normpath(os.path.join(cwd or root, m.group('file'))), root)
        for d in m.group('text').split(' ; '):
            out.add((rel, int(m.group('line')), m.group('code'), m.group('level'), m.group('state') or '', d))
    for m in re.finditer(r'^([^:\n]+):(\d+):\d+: (?:error: a rules-lint mark without a reason|warning: rules-lint: no '
                         r'control-flow graph of the coroutine (\S+))', text, re.M):
        rel = os.path.relpath(os.path.normpath(os.path.join(cwd or root, m.group(1))), root)
        out.add((rel, int(m.group(2)), 'MARK' if m.group(3) is None else 'NOCFG', '', '', m.group(3) or ''))
    return out


def pch_cases(top, root, entries, compiler, plugin, baseline, forced_header, compile_unit):
    """30. A unit under a precompiled header (DESIGN 1290): the plugin reads in the unit what the unit makes of the
    header and the unit's own declarations, the header's compile what the header holds; the two together give the
    plain compile's diagnostics."""
    pchs = os.path.join(top, 'pch')
    os.makedirs(pchs)
    # the baseline of case 19 (every gate finding): a new finding of a held header would fail the header's compile,
    # which then writes no precompiled header; with it every compile ends and the states compare as they are
    flags = ('baseline=' + baseline, 'info', 'all-warnings', 'all-details', 'show-walk')

    def build_pch(entry, header, pch, *plugin_args, with_plugin=True):
        """the header compiled as CMake compiles cmake_pch.hxx (an empty unit with the header forced, -x c++-header,
        -fpch-instantiate-templates): (exit status, its output)"""
        args = list(entry['arguments'][1:])
        i = args.index('-c')
        del args[i:i + 2]
        i = args.index('-o')
        del args[i:i + 2]
        unit = header + '.cxx'
        with open(unit, 'w') as f:
            f.write('/* the unit of the precompiled header */\n')
        cmd = compiler + args + ['-fpch-instantiate-templates', '-Xclang', '-emit-pch', '-Xclang', '-include',
                                 '-Xclang', header, '-x', 'c++-header', '-o', pch, '-c', unit]
        if with_plugin:
            cmd += ['-fplugin=' + plugin, PLUGIN_ARG + 'root=' + root] + [PLUGIN_ARG + a for a in plugin_args]
        r = subprocess.run(cmd, cwd=entry['directory'], capture_output=True, text=True)
        return r.returncode, r.stderr

    def with_pch(header, pch):
        return ('-Winvalid-pch', '-Xclang', '-include-pch', '-Xclang', pch, '-Xclang', '-include', '-Xclang', header)

    def walk_of(text):
        m = re.search(r'remark: rules-lint walk: (the unit\'s own|whole) \((.*)\)$', text, re.M)
        return (m.group(1), m.group(2)) if m else (None, None)

    def one(entry):
        """a unit plain, and its precompiled header (its own includes, as case 29's) with the unit under it"""
        rel = os.path.relpath(entry['file'], root)
        header = forced_header(entry)[1]
        pch = os.path.join(pchs, rel.replace('/', '_') + '.pch')
        _, plain_text, _ = compile_unit(entry, *flags)
        hrc, header_text = build_pch(entry, header, pch, *flags)
        _, unit_text, _ = compile_unit(entry, *flags, extra=with_pch(header, pch))
        return rel, header, pch, plain_text, hrc, header_text, unit_text

    with concurrent.futures.ThreadPoolExecutor(JOBS) as ex:
        results = list(ex.map(one, entries))
    walks = collections.Counter()
    by_unit = {}
    header_only = set()
    for rel, header, pch, plain_text, hrc, header_text, unit_text in results:
        plain = detail_rows(plain_text, root)
        held = detail_rows(header_text, root)
        unit = detail_rows(unit_text, root)
        walk, why = walk_of(unit_text)
        walks[walk] += 1
        by_unit[rel] = (header, pch, plain, held, unit, walk, why)
        built = os.path.exists(pch) and 'fatal error' not in header_text and 'fatal error' not in unit_text
        check(built and walk, '30. %s: the header and the unit under it compile (header exit %d, walk %s)\n%s%s' % (
            rel, hrc, walk, header_text[-2000:], unit_text[-2000:]))
        missing = sorted(plain - (held | unit))
        added = sorted(unit - plain)
        check(not missing and not added,
              '30. %s (%s walk: %s): the header\'s compile and the unit under it give the plain diagnostics: '
              'missing %s, added by the unit %s' % (rel, walk, why, missing[:8], added[:8]))
        # what the header's compile gives beyond the unit's plain compile: its own places decided without the bodies
        # a unit defines (V10, H3), a held header's include read from the header's compile (I1), as since DESIGN 1285
        header_only.update(held - plain)
    # the walks the fixtures fix: held.cxx its own, held_defines.cxx (a body the header's held_caller calls) whole;
    # every other unit its own, but those that define a function their header uses (more than half take their own)
    own = {u for u, v in by_unit.items() if v[5] == "the unit's own"}
    check('src/held.cxx' in own and by_unit['src/held_defines.cxx'][5] == 'whole'
          and 'sgcl::fixture_held::held_defined' in by_unit['src/held_defines.cxx'][6] and len(own) * 2 > len(by_unit),
          '30. the walks: held.cxx %s, held_defines.cxx %s (%s), %d of %d units their own' % (
              by_unit['src/held.cxx'][5], by_unit['src/held_defines.cxx'][5], by_unit['src/held_defines.cxx'][6],
              len(own), len(by_unit)))
    # each kind of loss of sgcl/fixture/held.hxx: a finding at a line of the header given by the unit alone (the
    # header's compile does not give it); a plugin that skips what the unit makes of the header, reads a unit-wide set
    # without the header's part or the header's checks without the unit's, or keeps the unit's walk where the unit
    # defines what the header calls, loses it
    _, _, plain, held, unit, _, _ = by_unit['src/held.cxx']
    with open(os.path.join(root, 'sgcl', 'fixture', 'held.hxx')) as f:
        header_lines = f.read().split('\n')

    def line_of(text, path='sgcl/fixture/held.hxx'):
        lines = header_lines if path == 'sgcl/fixture/held.hxx' else open(os.path.join(root, path)).read().split('\n')
        return [i + 1 for i, l in enumerate(lines) if text in l][0]

    kinds = [
        ('a specialization the unit makes', 'sgcl/fixture/held.hxx', 'std::vector<T> items;  // expect: C1', 'C1'),
        ('a member body the unit instantiates', 'sgcl/fixture/held.hxx', 'std::vector<T> copy;', 'C1'),
        ('a default member initializer the unit instantiates', 'sgcl/fixture/held.hxx', 'std::function<void()> call',
         'C4'),
        ('the header\'s managed types read by the unit', 'src/held.cxx', 'HeldMade* at', 'P1'),
        ('the unit\'s managed types read at the header\'s field', 'sgcl/fixture/held.hxx', 'HeldLater* at', 'P1'),
        ('the unit\'s managed types read in the header\'s destructor', 'sgcl/fixture/held.hxx', 'peer->touch();', 'D3'),
        ('the header\'s body the unit\'s call reads', 'src/held.cxx', 'return held_throws(x);', 'E4'),
        ('a mark on a line of the header', 'sgcl/fixture/held.hxx', 'std::vector<T> items;  // rules-lint: ok', 'C1'),
        ('the handle of the header named by the unit\'s state', 'sgcl/fixture/held.hxx', 'std::vector<char> buffer;',
         'M1'),
        # fix round 1: explicit instantiations, which have no declaration among the unit's own
        ('an explicit instantiation of a held function template', 'sgcl/fixture/held.hxx', 'std::vector<T> in;', 'C1'),
        ('an explicit instantiation of a held member template', 'sgcl/fixture/held.hxx',
         'C1: held.cxx\'s explicit instantiation of HeldHolder::keep', 'C1'),
        ('an explicit instantiation of a specialization the header made', 'sgcl/fixture/held.hxx',
         'C1: held.cxx\'s explicit instantiation of the specialization made here', 'C1'),
        # package 1275: R4 decided by a held body the unit's call reaches (E4's throws of the header read in the unit)
        ('the header\'s throwing body R4 reads through the unit\'s call', 'src/held.cxx',
         'R4: a throw between open and close, decided by held.hxx', 'R4'),
    ]
    for what, path, text, code in kinds:
        n = line_of(text, path)
        in_plain = {r for r in plain if r[:3] == (path, n, code)}
        in_unit = {r for r in unit if r[:3] == (path, n, code)}
        in_held = {r for r in held if r[:3] == (path, n, code)}
        check(in_plain and in_plain == in_unit and not in_held,
              '30. %s: %s:%d %s from the unit under the header alone, as plain (plain %s, the unit %s, the header %s)' % (
                  what, path, n, code, sorted(in_plain), sorted(in_unit), sorted(in_held)))
        if code == 'C1' and 'rules-lint: ok' in text:
            check(all(r[4] == 'marked' for r in in_unit), '30. %s: marked under the header %s' % (what, sorted(in_unit)))
    # the body a unit gives to what the header calls: held_defines.cxx walks whole, and E4 at held_caller's call is
    # its (the header's compile, which lacks the body, says E7's undecided instead)
    _, _, plain_d, held_d, unit_d, _, _ = by_unit['src/held_defines.cxx']
    n = line_of('return held_defined(x);')
    check({r for r in plain_d if r[:3] == ('sgcl/fixture/held.hxx', n, 'E4')} ==
          {r for r in unit_d if r[:3] == ('sgcl/fixture/held.hxx', n, 'E4')} != set()
          and not {r for r in held_d if r[:3] == ('sgcl/fixture/held.hxx', n, 'E4')},
          '30. the unit defining what the header calls: E4 at held.hxx:%d from its whole walk (plain %s, unit %s)' % (
              n, sorted(r for r in plain_d if r[1] == n), sorted(r for r in unit_d if r[1] == n)))
    # fix round 1: the body of a held pure virtual function, which clang does not mark used by a call through the
    # virtual dispatch: held_pure.cxx walks whole, and E4 at held_pure_call's call is its
    _, _, plain_p, held_p, unit_p, walk_p, why_p = by_unit['src/held_pure.cxx']
    n = line_of('return p.run(1);')
    check(walk_p == 'whole' and 'pure virtual' in why_p and
          {r for r in plain_p if r[:3] == ('sgcl/fixture/held.hxx', n, 'E4')} ==
          {r for r in unit_p if r[:3] == ('sgcl/fixture/held.hxx', n, 'E4')} != set()
          and not {r for r in held_p if r[:3] == ('sgcl/fixture/held.hxx', n, 'E4')},
          '30. the unit defining a held pure virtual function: walk %s (%s), E4 at held.hxx:%d (plain %s, unit %s)' % (
              walk_p, why_p, n, sorted(r for r in plain_p if r[1] == n), sorted(r for r in unit_p if r[1] == n)))
    # package 1275: R4 at a line of the header (held_open_throws, a place of the header alone, decided by the header's
    # held_throws, a method of the open object no throw): the header's compile gives the plain compile's row (its
    # answer, decided, is the tool's, held in case 1c's table)
    n = line_of('R4: a throw between open and close, decided by held_throws')
    r4_plain = {r for r in plain if r[:3] == ('sgcl/fixture/held.hxx', n, 'R4')}
    r4_held = {r for r in held if r[:3] == ('sgcl/fixture/held.hxx', n, 'R4')}
    check(r4_plain and r4_plain == r4_held,
          '30. R4 at held.hxx:%d, the header\'s own: plain %s, the header\'s compile %s' % (
              n, sorted(r4_plain), sorted(r4_held)))
    print('30. under a precompiled header: %d units, walks %s; %d kinds of loss of held.hxx from the unit alone; %d '
          'rows of the headers\' own compiles beyond the plain ones (%s)' % (
              len(by_unit), dict(walks), len(kinds), len(header_only),
              ', '.join(sorted('%s:%d %s' % r[:3] for r in header_only))))

    # 31. the header's mark: a header the plugin did not compile, or compiled with other settings (dirs), holds
    # declarations the lint did not read as this compile reads them: the unit walks whole, with the plain diagnostics
    entry = [e for e in entries if e['file'].endswith('/src/held.cxx')][0]
    header, _, plain, _, _, _, _ = by_unit['src/held.cxx']
    for name, args, with_plugin, reason in (
            ('no plugin', (), False, 'the header has no mark of the plugin'),
            ('other dirs', flags + ('dirs=src/,sgcl/fixture/',), True, 'the header\'s mark has other settings')):
        pch = os.path.join(pchs, 'held-%s.pch' % name.replace(' ', '-'))
        hrc, header_text = build_pch(entry, header, pch, *args, with_plugin=with_plugin)
        _, unit_text, _ = compile_unit(entry, *flags, extra=with_pch(header, pch))
        walk, why = walk_of(unit_text)
        unit = detail_rows(unit_text, root)
        own = [r for r in unit if r[:3] == ('sgcl/fixture/held.hxx', line_of('std::vector<tracked_ptr<HeldPeer>> peers;'),
                                            'C1')]
        check(os.path.exists(pch) and walk == 'whole' and why == reason and unit == plain and own,
              '31. a header with %s: the unit walks whole (%s: %s) with the plain diagnostics, the header\'s own C1 '
              'among them %s (missing %s, added %s)' % (
                  name, walk, why, own, sorted(plain - unit)[:5], sorted(unit - plain)[:5]))
    print('31. a header without the mark or with other settings: the unit walks whole')


def shared_list_case():
    """36. the tool's list of the files where C1 leaves std's shared ownership alone is lint_shared_ptr's ALLOWED."""
    spec = importlib.util.spec_from_file_location('lint_shared_ptr', os.path.join(TREE, 'tools', 'lint_shared_ptr.py'))
    lsp = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(lsp)
    with open(os.path.join(TREE, 'tools', 'rules_lint', 'rules_lint.cpp'), encoding='utf-8') as f:
        source = f.read()
    m = re.search(r'SharedInteropFiles\[\] = \{([^}]*)\}', source)
    tool = sorted(re.findall(r'"([^"]+)"', m.group(1))) if m else None
    want = sorted(f for f, _ in lsp.ALLOWED)
    check(tool == want, '36. the tool\'s SharedInteropFiles %s are lint_shared_ptr\'s ALLOWED %s' % (tool, want))
    print('36. C1 beside lint_shared_ptr: one list (%s)' % ', '.join(want))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--keep', help='keep the scratch tree in this directory')
    ap.add_argument('--tool', help='a built tool to test instead of the one tools/rules_lint/build.sh builds')
    ap.add_argument('--plugin', help='a built plugin to test instead of the one tools/rules_lint/build.sh --plugin '
                    'builds (case 22 then names the difference)')
    ap.add_argument('-j', '--jobs', type=int, default=8,
                    help='the parallelism of the driver\'s runs (eight by default)')
    a = ap.parse_args()
    if a.jobs < 1:
        ap.error('-j: at least 1')
    global JOBS
    JOBS = a.jobs

    b = subprocess.run(['sh', os.path.join(TREE, 'tools', 'rules_lint', 'build.sh')], capture_output=True, text=True)
    if b.returncode == 77:
        print('SKIP: ' + b.stderr.strip())
        return 77
    if b.returncode != 0:
        print(b.stdout + b.stderr)
        print('FAIL: the tool did not build')
        return 1
    tool = a.tool or b.stdout.strip().split('\n')[-1]
    b = subprocess.run(['sh', BUILD_SH, '--plugin'], capture_output=True, text=True)
    if b.returncode != 0:
        print(b.stdout + b.stderr)
        print('FAIL: the plugin did not build')
        return 1
    plugin = a.plugin or b.stdout.strip().split('\n')[-1]

    scratch = a.keep or tempfile.mkdtemp(prefix='sgcl-rules-lint-test-')
    root = os.path.join(os.path.realpath(scratch), 'tree')
    if os.path.exists(root):
        shutil.rmtree(root)
    shutil.copytree(FIXTURES, root)
    try:
        cdb, units = write_cdb(root)
        expected = expectations(root)

        # 1. the findings, exactly
        code, text, rows = run(root, cdb, tool)
        got = {}
        for r in rows:
            got.setdefault((r['file'], r['line']), {})[r['code']] = r['state']
        check(code == 1, 'a run with new findings exits 1 (got %d)\n%s' % (code, text))
        check('unit failed' not in text, 'every fixture unit is read\n' + text)
        for key in sorted(set(expected) | set(got)):
            want = expected.get(key, {})
            have = got.get(key, {})
            check(want == have, '%s:%d: expected %s, found %s' % (key[0], key[1], want or 'nothing', have or 'nothing'))
        total = sum(len(v) for v in expected.values())
        print('1. %d units, %d expected findings on %d lines with expectations, %d found' % (
            units, total, len(expected), len(rows)))
        # the fix round of package 1459 (the review's D2): an old copy on the right of an assignment keeps its row's
        # state where a road reaches the left side, and the road's store stands beside it in the row
        for store in ('x assigned', 'items.front() assigned'):
            beside = [r for r in rows if r['code'] == 'D3' and r['file'] == 'src/roads_beside.cxx' and
                      any(store + ': a store into the dying object' in d for d in r['details'])]
            check(len(beside) == 1 and beside[0]['state'] == 'NEW' and 'roads' not in beside[0] and
                  any('b copied by an assignment' in d for d in beside[0]['details']),
                  'the row of "%s" holds the old copy beside the road\'s store, its state NEW: %s' % (store, beside))

        # 1a. the roads of package 1459 beside the old walks (its fix round, the review's D1-D3): a run without the
        # roads (the driver's --without-roads, the tool's --no-roads) gives the rows of the old matchers' steps alone;
        # each of them stands in the run with the roads in the same state, holding every finding it holds and found
        # by an old road (no "roads"), every row of the run with the roads that no road found is one of them, and no
        # finding of the run without the roads carries one
        _, text_off, rows_off = run(root, cdb, tool, '--without-roads')
        check(rows_off and 'unit failed' not in text_off, '1a. the run without the roads reads every unit\n' + text_off)
        on = {(r['code'], r['file'], r['line']): r for r in rows}
        off = {(r['code'], r['file'], r['line']): r for r in rows_off}
        for k, r in sorted(off.items()):
            o = on.get(k)
            check('roads' not in r and o is not None and o['state'] == r['state'] and 'roads' not in o and
                  set(r['details']) <= set(o['details']),
                  '1a. %s %s:%d: without the roads %s %s; with them %s' % (
                      k[0], k[1], k[2], r['state'], r['details'],
                      '%s %s, roads %s' % (o['state'], o['details'], o.get('roads')) if o else 'nothing'))
        for k, o in sorted(on.items()):
            check('roads' in o or k in off, '1a. %s %s:%d: %s %s with the roads, found by no road, and nothing '
                  'without them' % (k[0], k[1], k[2], o['state'], o['details']))
        print('1a. without the roads: %d rows; with them %d rows, %d of them a road\'s alone' % (
            len(off), len(on), sum(1 for o in on.values() if 'roads' in o)))
        # H1 names the coroutine a plain entry returns, M1 the handle whose state a record is (DESIGN 873)
        joined = [(r['code'], ' '.join(r['details'])) for r in rows]
        h1 = [d for c, d in joined if c == 'H1' and 'returned_by_an_entry' in d]
        check(len(h1) == 1 and 'returned by sgcl::fixture::returned_by_an_entry::async_read()' in h1[0],
              'H1 names the plain entry that returns the coroutine: %s' % h1)
        m1 = [d for c, d in joined if c == 'M1' and 'HandleState::buffer' in d]
        check(len(m1) == 1 and 'the state of the handle sgcl::fixture::plain_handle' in m1[0],
              'M1 names the handle whose state the record is: %s' % m1)
        # package 1341 (review D3): a value a walk names is the least by name, never the first the order of
        # addresses met: D3's managed holder, E4's throw, W4's wake, E5's broken precondition
        named_by = (('D3', 'SharedPart::~SharedPart', 'held by value in AlphaHolder', 'ZetaHolder'),
                    ('E4', 'fixture_e4_order::calls_both', 'which throws std::overflow_error', 'runtime_error'),
                    ('W4', 'fixture_w3_order::through_twice', '::close', 'try_send'),
                    ('E5', 'e5_twice::value', 'which throws std::invalid_argument', 'out_of_range'))
        for c, who, named, other in named_by:
            ds = [d for k, d in joined if k == c and who in d]
            check(len(ds) == 1 and named in ds[0] and other not in ds[0],
                  '%s of %s names %r, not %r: %s' % (c, who, named, other, ds))
        # M1 answers a field on a cycle the same in either order the records are read (DESIGN 882)
        for field in ('head', 'tail'):
            pair = [[d.split(' | ')[0].replace(str(k), '#') for c, d in joined
                     if c == 'M1' and 'field sgcl::fixture::Cycle%s%d::' % (field.capitalize(), k) in d]
                    for k in (1, 2)]
            check(len(pair[0]) == 1 and pair[0] == pair[1] and 'CycleA#::s' in pair[0][0],
                  'M1 gives the cycle\'s %s the same detail in both orders: %s' % (field, pair))
        # V3's fallback leaves a trace: the unit and the coroutine in the summary, counted on its last line; its
        # findings say they were read in the order of the source (DESIGN 918)
        fallbacks = re.findall(r'^fallback: (\S+) (\S+) \((\S+?):(\d+),', text, re.M)
        check(fallbacks == [('src/awaits.cxx', 'fixture_fallback', 'src/awaits.cxx', fallbacks[0][3] if fallbacks else '')]
              and re.search(r', 1 fallback, \d+ by a new road; per code', text),
              'the summary lists the coroutine V3 read in the order of the source: %s\n%s' % (fallbacks, text))
        # the lines of sgcl/ and src/ the run did not read, counted in the summary (package 1459, N.19 of
        # design-review-N): the fixtures' branches of #if that no unit compiles are among them
        unread = re.search(r'^rules_lint: (\d+) lines of sgcl/ and src/ in (\d+) files lie in branches the run did '
                           r'not read$', text, re.M)
        check(unread and int(unread.group(1)) > 0, 'the summary counts the lines no unit read: %s' % (
            unread.group(0) if unread else text[-2000:]))
        # V8-V10 carry the function, the parameter's type, the answer and the form asked (DESIGN 1031); the answer
        # of the unit with the body replaces the "undecided" of src/elements_user.cxx, a template keeps when one of
        # its instantiations keeps, and V8 reads, V9 keeps or is undecided
        params = [r for r in rows if r['code'] in ('V8', 'V9', 'V10')]
        check(params and all(all(r.get(k) for k in ('function', 'type', 'answer', 'form')) for r in params),
              'every V8-V10 row names the function, the type, the answer and the form: %s' % [
                  r for r in params if not all(r.get(k) for k in ('function', 'type', 'answer', 'form'))])
        check(all((r['answer'] == 'reads') == (r['code'] == 'V8') for r in params if r['code'] != 'V10'),
              'V8 is the answer "reads", V9 "keeps" or "undecided"')
        answer = {r['function']: (r['code'], r['answer'], r.get('why', '')) for r in params}
        check(answer.get('sgcl::fixture::sum_of', ('',))[0] == 'V8'
              and answer.get('sgcl::fixture::maybe_keep', ('', ''))[:2] == ('V9', 'keeps')
              and answer.get('sgcl::fixture::declared_only', ('', '', ''))[1:] == ('undecided',
                                                                                  'its body lies in another unit')
              and answer.get('sgcl::fixture::never', ('', '', ''))[2] == 'a template the unit does not instantiate'
              and answer.get('sgcl::fixture::keep_bytes', ('', ''))[:2] == ('V10', 'keeps')
              and answer.get('sgcl::fixture::note::note', ('', ''))[:2] == ('V10', 'keeps')
              and answer.get('sgcl::fixture::holder::holder', ('', '', ''))[2] == 'a member initializer'
              and 'sgcl::fixture::room_of' not in answer and 'sgcl::fixture::owner_of' not in answer,
              'the answers of V8-V10 across the two units of sgcl/fixture/elements.hxx: %s' % answer)
        check(any('it calls capacity(), which a span does not have' in d for c, d in joined if c == 'V8'),
              'V8 names a call of capacity() on plain elements')
        forms = {r['function']: r['form'] for r in params}
        check(forms.get('sgcl::fixture::max_of', '').startswith('span<int> where it writes the elements')
              and forms.get('sgcl::fixture::written') == 'span<const byte>',
              'a slice<T> whose elements are not const is asked span<T> where it writes them: %s' % forms)
        # the review of 1031 (fix round 1): an insert through a pointer keeps; a std callee that may store through
        # another argument, and a structured binding, are undecided; a coroutine of the unit keeps bytes (V10)
        got = {f: answer.get('sgcl::fixture::' + f, ('', ''))[:2] for f in (
            'into_pointer', 'via_alias', 'swapped', 'exchanged', 'bound', 'constructed', 'bytes_to_task')}
        check(got == {'into_pointer': ('V9', 'keeps'), 'via_alias': ('V9', 'keeps'), 'swapped': ('V9', 'undecided'),
                      'exchanged': ('V9', 'undecided'), 'bound': ('V9', 'undecided'),
                      'constructed': ('V9', 'undecided'), 'bytes_to_task': ('V10', 'keeps')},
              'the keeping forms of the review of 1031: %s' % got)
        # each callee's answer is kept per parameter: the fan of src/fan.cxx (eight calls a level, five levels, for
        # V8 and for V10) is walked once per helper, 12 walks, where a walk per call site made 14045
        walks = unit_walks(root, cdb, tool, os.path.join(root, 'src', 'fan.cxx'))
        check(walks is not None and walks <= 64, 'the fan of src/fan.cxx: %s walks (a walk per call site: 14045)'
              % walks)
        print('1b. the fan of src/fan.cxx: %s walks of V8-V10 parameters' % walks)
        ordered = [d for c, d in joined if c == 'V3' and '| fixture_fallback' in d]
        check(len(ordered) == 5 and all('(no control-flow graph: in the order of the source)' in d for d in ordered),
              'the fallback\'s findings say so: %s' % ordered)

        # the escape codes (DESIGN 1042): each row names the function or class, the kind, the answer and why, every
        # unit's under 'items'; the answers the fixtures fix: undecided where the tree cannot tell
        escape = [r for r in rows if r['code'] in ESCAPE]
        check(escape and all(all(r.get(k) for k in ('name', 'kind', 'answer', 'why', 'items')) and
                             r['answer'] in ('decided', 'undecided') for r in escape),
              'every escape row names the function or class, the kind, the answer and why: %s' % [
                  r for r in escape if not all(r.get(k) for k in ('name', 'kind', 'answer', 'why', 'items'))])
        named = {(r['code'], r['name'], r['kind']): r['answer'] for r in escape}
        # package 1517: one P6 row a holder and function, whose detail names the use after another branch's event
        branch_line = next(i for i, l in enumerate(open(os.path.join(FIXTURES, 'src', 'kept_places.cxx'),
                                                        encoding='utf-8').read().split('\n'), 1)
                           if "the other branch's use" in l)
        branches = [r for r in escape if r['code'] == 'P6' and r['name'] == 'sgcl::fixture::p6_branches']
        check(len(branches) == 1 and 'later uses at src/kept_places.cxx:%d' % branch_line in branches[0].get('why', ''),
              "P6's row names the other branch's use at line %d: %s" % (branch_line, branches))
        # its last round: a callback entered after the program's code (DESIGN 1536), the places its context carries
        entered = [r for r in escape if r['code'] == 'P6' and r['kind'] == "a place a callback's context carries"]
        check(len(entered) == 2 and all(r['answer'] == 'undecided' for r in entered),
              "P6 lists the two callbacks' context places, undecided: %s" % entered)
        # a construction of the program's value names itself apart from a getter's call (the readers' stated limit)
        built = "a construction of the program's value (the readers' stated limit)"
        construct = [r for r in escape if r['code'] == 'P6' and r['name'] == 'sgcl::fixture::p6_construct']
        getter = [r for r in escape if r['code'] == 'P6' and r['name'] == 'sgcl::fixture::p6_callable']
        check(len(construct) == 1 and built in ' '.join(construct[0]['details']) and
              getter and not any(built in ' '.join(r['details']) for r in getter),
              "P6 names a construction apart from another call: %s / %s" % (construct, getter))
        want = {
            ('H3', 'sgcl::fixture::empty_handle::size', 'an out-of-line method'): 'decided',
            ('H3', 'sgcl::fixture::empty_handle::_get', 'a method reached untested'): 'decided',
            ('H3', 'sgcl::fixture::empty_handle::async_count', 'a word handed to a coroutine'): 'decided',
            ('K3', 'sgcl::fixture::keeps_key', 'kept past close()'): 'decided',
            ('K3', 'sgcl::fixture::hands_key', 'kept past close()'): 'undecided',
            ('K3', 'sgcl::fixture::open_key', 'no close()'): 'undecided',
            ('K4', 'sgcl::fixture::key_holder::to_string', 'text as secret_bytes'): 'decided',
            ('E5', 'sgcl::fixture::e5_value::count', 'a getter'): 'undecided',
            ('E5', 'sgcl::fixture::e5_value::value', 'a getter'): 'undecided',
            ('E5', 'sgcl::fixture::operator+', 'an operator'): 'decided',
            ('H3', 'sgcl::fixture::remote_handle::size', 'an out-of-line method'): 'undecided',
            ('H3', 'sgcl::fixture::depth_handle::size_sync', 'a word handed to a coroutine'): 'decided',
            ('H3', 'sgcl::fixture::depth2_handle::size_sync', 'a word handed to a coroutine'): 'decided',
            ('H3', 'sgcl::fixture::chain_handle::async_size', 'a word handed to a coroutine'): 'decided',
            ('H3', 'sgcl::fixture::escape_read', 'a helper reached untested'): 'decided',
            ('H3', 'sgcl::fixture::misc_handle::counted', 'an out-of-line method'): 'decided',
            ('K3', 'sgcl::fixture::drop_key', 'kept past close()'): 'decided',
            ('L1', 'sgcl::fixture::doc_node', 'not explicit'): 'undecided',
            ('L1', 'sgcl::fixture::store_parsed', 'no literal constructor'): 'undecided',
            ('L1', 'sgcl::fixture::bool_deleted', 'no deleted nullptr_t constructor'): 'decided',
            ('M2', 'sgcl::fixture::M2Templ<sgcl::fixture::M2Fixed>::counters', 'a fixed-size unique_ptr'): 'decided',
            ('P2', 'sgcl::fixture::p2_derived', 'raw addresses beside a tracked owner'): 'decided',
            ('P2', 'sgcl::fixture::p2_remote_zeroed', 'raw addresses beside a tracked owner'): 'undecided',
            ('K2', 'sgcl::fixture::k2_new_array', 'a heap state'): 'decided',
            ('K2', 'sgcl::fixture::k2_unique_array', 'a heap state'): 'decided',
            ('K2', 'sgcl::fixture::k2_writer', 'a record holding a growing buffer'): 'decided',
            ('K2', 'sgcl::fixture::K2Session::login', 'a member'): 'decided',
            ('K2', 'sgcl::fixture::k2_box', 'a record owning heap state'): 'decided',
            ('K2', 'sgcl::fixture::k2_mac', 'a local'): 'undecided',
            ('M2', 'sgcl::fixture::M2Record::design', 'a mark citing a DESIGN entry'): 'undecided',
            ('M2', 'sgcl::fixture::M2Record::fixed', 'a fixed-size unique_ptr'): 'decided',
            ('P2', 'sgcl::fixture::p2_iterator', 'an iterator'): 'decided',
            ('S4', 'sgcl::fixture::split_pair', 'pieces in pair'): 'decided',
            ('K2', 'sgcl::fixture::k2_heap', 'a heap state'): 'decided',
            # fix round 2: a template's zeroing destructor, a gate's lambda, a record's growing member, a cut, a
            # record held by value
            ('P2', 'sgcl::fixture::P2UnzeroedIter', 'an iterator'): 'decided',
            ('K3', 'sgcl::fixture::k3_later_key', 'kept past close()'): 'undecided',
            ('K2', 'sgcl::fixture::k2_login', 'a record holding a growing buffer'): 'decided',
            ('K2', 'sgcl::fixture::k2_cut', 'a local'): 'undecided',
            ('K2', 'sgcl::fixture::k2_keeper', 'a record holding a growing buffer'): 'decided',
            ('M2', 'sgcl::fixture::M2Inner::counters', 'a fixed-size unique_ptr'): 'decided',
            ('M2', 'sgcl::fixture::M2InnerT<int>::counters', 'a fixed-size unique_ptr'): 'decided',
            # DESIGN 1052 (sgcl/fixture/seven.hxx, src/seven.cxx, tests/seven_test.cxx)
            ('V11', 'sgcl::fixture::template_keeper::template_keeper<T>', 'a constructor of a class template'): 'decided',
            ('V11', 'sgcl::fixture::callback_keeper::callback_keeper', 'a constructor template'): 'decided',
            ('V12', 'sgcl::fixture::log_text', 'a function'): 'decided',
            ('V12', 'sgcl::fixture::log_two', 'a function'): 'decided',
            ('V12', 'sgcl::fixture::log_alias', 'a function'): 'decided',
            ('V12', 'sgcl::fixture::named_text::named_text', 'a constructor'): 'decided',
            # DESIGN 1076: its parameter `b` is used only as a pointer's truth and its name says nothing
            ('V12', 'sgcl::fixture::operator==', 'an operator'): 'undecided',
            ('H4', 'sgcl::fixture::untested_handle', 'an empty handle'): 'decided',
            ('H4', 'sgcl::fixture::assigned_handle', 'an empty handle'): 'decided',
            ('H4', 'sgcl::fixture::bare_handle', 'an empty handle'): 'decided',
            # the unit that holds the default constructor gives the kind, the tests' unit does not
            ('H4', 'sgcl::fixture::stateful_handle', 'a handle whose default constructor makes its state'): 'decided',
            ('H5', 'sgcl::fixture::untested_handle', 'a handle with the protocol'): 'decided',
            ('H5', 'sgcl::fixture::refused_handle', 'a handle with the protocol'): 'decided',
            ('H5', 'sgcl::fixture::made_only_handle', 'a handle with the protocol'): 'decided',
            ('P4', 'sgcl::fixture::(anonymous namespace)::P4Holder::read', 'a reference'): 'decided',
            ('P4', 'sgcl::fixture::p4_flat', 'a reference'): 'decided',
            ('P4', 'sgcl::fixture::p4_erase', 'a reference'): 'undecided',
            ('P4', 'sgcl::fixture::p4_clear', 'an iterator'): 'decided',
            ('P4', 'sgcl::fixture::p4_unordered', 'an iterator'): 'decided',
            ('P4', 'sgcl::fixture::p4_loop', 'an iterator'): 'decided',
            ('P4', 'sgcl::fixture::p4_node_loop', 'an iterator'): 'undecided',
            ('P4', 'sgcl::fixture::p4_call', 'a reference'): 'undecided',
            ('P4', 'sgcl::fixture::p4_pointer', 'a pointer'): 'decided',
            ('P4', 'sgcl::fixture::p4_alias', 'a reference'): 'decided',
            ('P4', 'sgcl::fixture::p4_emplaced', 'an iterator'): 'decided',
            ('R3', 'sgcl::fixture::R3Self::arm', 'a timer keeping its maker'): 'decided',
            ('R3', 'sgcl::fixture::R3Self::arm_locked', 'a timer keeping its maker'): 'decided',
            ('R3', 'sgcl::fixture::R3Pool::put', 'a timer keeping its maker'): 'decided',
            ('R3', 'sgcl::fixture::R3Pool::put_unknown', 'a timer keeping its maker'): 'undecided',
            ('R3', 'sgcl::fixture::R3Tick::start', 'a ticker keeping its maker'): 'decided',
            ('K5', 'sgcl::fixture::k5_text', "a url's text"): 'decided',
            ('K5', 'sgcl::fixture::k5_concat', "a url's text"): 'decided',
            ('K5', 'sgcl::fixture::k5_named', 'a text named as a URL'): 'undecided',
            ('K5', 'sgcl::fixture::k5_local', "a url's text"): 'decided',
            ('K5', 'sgcl::fixture::k5_function', "a url's text"): 'decided',
            # fix round 1 (the review of DESIGN 1052): sorted_multimap, a local iterator after a rehash and after an
            # insertion, a helper raw on one path, a helper of another name followed one call deep
            ('P4', 'sgcl::fixture::p4_multi', 'an iterator'): 'decided',
            ('P4', 'sgcl::fixture::p4_local', 'a local iterator'): 'decided',
            ('P4', 'sgcl::fixture::p4_local_insert', 'a local iterator'): 'undecided',
            # package 1467: an end() assigned another position before the erasure (p4_end, its end() kept, gives none)
            ('P4', 'sgcl::fixture::p4_end_assigned', 'an iterator'): 'undecided',
            # the review of package 1467 (D1): an end() moved off the end before the erasure
            ('P4', 'sgcl::fixture::p4_end_stepped', 'an iterator'): 'undecided',
            ('P4', 'sgcl::fixture::p4_end_stepped_post', 'an iterator'): 'undecided',
            ('P4', 'sgcl::fixture::p4_end_advanced', 'an iterator'): 'undecided',
            ('P4', 'sgcl::fixture::p4_end_swapped', 'an iterator'): 'undecided',
            ('P4', 'sgcl::fixture::p4_end_helped', 'an iterator'): 'undecided',
            ('K5', 'sgcl::fixture::k5_half', "a url's text"): 'decided',
            ('K5', 'sgcl::fixture::k5_hidden', "a url's text"): 'decided',
            # fix round 2 (the re-review): a helper's copy of its parameter, followed into the message
            ('K5', 'sgcl::fixture::k5_copied', "a url's text"): 'decided',
            # package 1517 (src/kept_places.cxx): P6's kinds and answers
            ('P6', 'sgcl::fixture::p6_found', 'a place found here'): 'decided',
            ('P6', 'sgcl::fixture::p6_member', 'a place found here'): 'decided',
            ('P6', 'sgcl::fixture::(anonymous namespace)::p6_fields', 'a place given by the caller'): 'decided',
            ('P6', 'sgcl::fixture::p6_entry', 'a place a caller of another unit gives'): 'undecided',
            ('P6', 'sgcl::fixture::p6_frame', "a frame's field"): 'decided',
            ('P6', 'sgcl::fixture::p6_count', 'a count read before the event'): 'decided',
            ('P6', 'sgcl::fixture::p6_gathered', 'places gathered in a container'): 'decided',
            ('P6', 'sgcl::fixture::p6_sorted', "an element core's iteration hands out"): 'undecided',
            ('P6', 'sgcl::fixture::p6_sorted_plain', 'an entry core gathers in key order'): 'decided',
            ('P6', 'sgcl::fixture::p6_sorted_plain', "an element core's iteration hands out"): 'undecided',
            ('P6', 'sgcl::fixture::p6_each', "an element core's iteration hands out"): 'undecided',
            ('P6', 'sgcl::fixture::p6_made_then', 'a place found here'): 'decided',
            ('P6', 'sgcl::fixture::p6_refind_other', 'a place found here'): 'decided',
            ('P6', 'sgcl::fixture::p6_lambda_reads', 'a place found here'): 'decided',
            ('P6', 'sgcl::fixture::p6_const_record', "a frame's field"): 'decided',
            ('P6', 'sgcl::fixture::p6_record_kept', "a frame's field"): 'decided',
            ('P6', 'sgcl::fixture::p6_other_mark', 'a place found here'): 'decided',
            ('P6', 'sgcl::fixture::p6_branches', 'a place found here'): 'decided',
            ('P6', 'sgcl::fixture::p6_seen_by_event', "a frame's field"): 'decided',
            # its last round: the held forms of the landed walks and the program's code of DESIGN 1536
            ('P6', 'sgcl::fixture::P6Counter::p6_counter', 'a place found here'): 'decided',
            ('P6', 'sgcl::fixture::p6_undecided', 'a place found here'): 'decided',
            ('P6', 'sgcl::fixture::p6_way_other', 'a place found here'): 'decided',
            ('P6', 'sgcl::fixture::p6_graph_place', 'a place found here'): 'decided',
            ('P6', 'sgcl::fixture::p6_count_program', 'a place found here'): 'undecided',
            ('P6', 'sgcl::fixture::p6_getter_end', 'a place found here'): 'decided',
            ('P6', 'sgcl::fixture::p6_getter_reads', 'a place found here'): 'undecided',
            ('P6', 'sgcl::fixture::p6_ran_unset', 'a place found here'): 'decided',
            # DESIGN 1076 (sgcl/fixture/two.hxx, src/two.cxx, src/two_user.cxx)
            ('S5', 'sgcl::fixture::two_names::all', 'a public function'): 'decided',
            ('S5', 'sgcl::fixture::two_list::names', 'a public function'): 'decided',
            ('S5', 'sgcl::fixture::two_list::converted', 'a public function'): 'decided',
            ('S5', 'sgcl::fixture::two_list::State::names_slice', 'a method of a state'): 'decided',
            ('R3', 'sgcl::fixture::TwoQueueState<int>::push', 'a timer keeping its maker'): 'decided',
            ('R3', 'sgcl::fixture::(anonymous namespace)::TwoLocal::go', 'a timer keeping its maker'): 'decided',
            ('V12', 'sgcl::fixture::two_label', 'a function'): 'decided',
            ('V12', 'sgcl::fixture::two_unknown', 'a function'): 'undecided',
            ('V12', 'sgcl::fixture::two_reason', 'a function'): 'decided',
            ('V12', 'sgcl::fixture::log_text', 'a function'): 'decided',
            ('R4', 'sgcl::fixture::r4_never', 'a path out without close()'): 'decided',
            ('R4', 'sgcl::fixture::r4_one_path', 'a path out without close()'): 'decided',
            ('R4', 'sgcl::fixture::r4_descriptor', 'a path out without close()'): 'decided',
            ('R4', 'sgcl::fixture::r4_opendir', 'a path out without close()'): 'decided',
            ('R4', 'sgcl::fixture::r4_throws', 'a throw between open and close'): 'decided',
            ('R4', 'sgcl::fixture::r4_may_throw', 'a throw between open and close'): 'undecided',
            ('R4', 'sgcl::fixture::r4_own_then_other', 'a throw between open and close'): 'undecided',
            ('R4', 'sgcl::fixture::r4_lent', 'a path out without close()'): 'undecided',
            ('R4', 'sgcl::fixture::r4_lent_other', 'a path out without close()'): 'decided',
            ('R4', 'sgcl::fixture::r4_desc_count', 'a path out without close()'): 'decided',
            ('R4', 'sgcl::fixture::r4_borrowed', 'a path out without close()'): 'decided',
            ('R4', 'sgcl::fixture::r4_borrowed2', 'a path out without close()'): 'decided',
            # package 1275 round 2: the rows of case 30's held fixtures, decided by the header's held_throws
            ('R4', 'sgcl::fixture_held::held_open_throws', 'a throw between open and close'): 'decided',
            ('R4', 'unit_open', 'a throw between open and close'): 'decided',
            ('V13', 'sgcl::fixture::two_keep', 'a function'): 'decided',
            ('V13', 'sgcl::fixture::two_from', 'a function'): 'decided',
            ('V13', 'sgcl::fixture::two_write', 'a function'): 'decided',
            ('V13', 'sgcl::fixture::two_trailing', 'a function'): 'decided',
            # package 1084 (sgcl/fixture/later.hxx, src/later.cxx, src/later_shared.hxx, src/later_user.cxx,
            # src/net/later_net.cxx): S5 over the pieces of a member's slice, V12 where the copy is counted by the
            # text, K5 over an error made by braces or by an assignment into its field, X3, G3, G4
            ('S5', 'sgcl::fixture::later_names::head', 'a public function'): 'decided',
            ('S5', 'sgcl::fixture::later_names::middle', 'a public function'): 'decided',
            ('S5', 'sgcl::fixture::later_names::tail', 'a public function'): 'decided',
            ('V12', 'sgcl::fixture::later_copy', 'a function'): 'decided',
            ('V12', 'sgcl::fixture::later_cast_copy', 'a function'): 'decided',
            ('V12', 'sgcl::fixture::later_local_count', 'a function'): 'decided',
            ('V12', 'sgcl::fixture::later_view_count', 'a function'): 'decided',
            ('K5', 'sgcl::fixture::(anonymous namespace)::k5_braced', "a url's text"): 'decided',
            ('K5', 'sgcl::fixture::(anonymous namespace)::k5_assigned', "a url's text"): 'decided',
            ('K5', 'sgcl::fixture::(anonymous namespace)::k5_braced_here', "a url's text"): 'decided',
            ('K5', 'sgcl::fixture::(anonymous namespace)::k5_assigned_here', "a url's text"): 'decided',
            ('X3', 'sgcl::fixture::LaterState::closing', 'two written atomics on one line'): 'decided',
            ('X3', 'sgcl::fixture::LaterState::drops', 'two written fields on one line'): 'decided',
            ('X3', 'sgcl::fixture::LaterState::cap', 'a written field beside a read one'): 'undecided',
            ('G3', 'sgcl::fixture::later_net::g3_unchecked', 'no admission check'): 'decided',
            ('G3', 'sgcl::fixture::later_net::g3_inside', 'a check only inside the started task'): 'decided',
            ('G3', 'sgcl::fixture::later_net::g3_elsewhere', 'no admission check'): 'undecided',
            ('G3', 'sgcl::fixture::later_net::g3_helper', 'a check only inside the started task'): 'decided',
            ('G3', 'sgcl::fixture::later_net::g3_unknown_call', 'no admission check'): 'undecided',
            # package 1467: a size bound is no admission, nor is a cap of no connection in the loop
            ('G3', 'sgcl::fixture::later_net::g3_size_bound', 'no admission check'): 'decided',
            ('G3', 'sgcl::fixture::later_net::g3_queue_bound', 'no admission check'): 'decided',
            ('G3', 'sgcl::fixture::later_net::g3_try_other', 'no admission check'): 'decided',
            ('G4', 'sgcl::fixture::later_net::g4_direct', 'a key not unmapped'): 'decided',
            ('G4', 'sgcl::fixture::later_net::Places::enter_address', 'a key not unmapped'): 'decided',
            ('G4', 'sgcl::fixture::later_net::Places::enter_alone', 'a key not unmapped'): 'undecided',
            ('G4', 'sgcl::fixture::later_net::g4_cycle', 'a key not unmapped'): 'decided',
            ('G4', 'sgcl::fixture::later_net::g4_made_mapped', 'a key not unmapped'): 'decided',
            # package 1467 (sgcl/fixture/bindings.hxx, src/bindings.cxx): U1 per called method, undecided where the
            # walk reaches a body no unit holds
            ('U1', 'bindings', 'a call while the unique_ptr holds the object'): 'decided',
            ('U1', 'bindings_elsewhere', 'a call while the unique_ptr holds the object'): 'undecided',
            ('U1', 'sgcl::fixture::StartsBinder', 'a method of this the constructor calls'): 'decided',
            ('U1', 'sgcl::fixture::Bound', 'a binding in a constructor'): 'decided',
            # package 1481 (src/bindings_defs.cxx, src/bindings_more.cxx): U1's join across units, a binding the
            # body's unit reaches decided, its walk reaching a body no unit holds or a cycle of two units undecided;
            # the forms of the review of 1467's O1 followed
            ('U1', 'bindings_joined_bind', 'a call while the unique_ptr holds the object'): 'decided',
            ('U1', 'bindings_joined_unseen', 'a call while the unique_ptr holds the object'): 'undecided',
            ('U1', 'bindings_o1', 'a call while the unique_ptr holds the object'): 'decided',
            # package 1506: the join reads a void pointer's walk too (box's constructor and traced_place_slow)
            ('U1', 'sgcl::fixture::UntypedFar', 'a method of this the constructor calls'): 'undecided',
            # package 1481: G3's cap by a count's name (O3), a helper's read before its check (O4), the join across
            # units (src/net/later_net_defs.cxx)
            ('G3', 'sgcl::fixture::later_net::g3_window_bits', 'no admission check'): 'decided',
            ('G3', 'sgcl::fixture::later_net::g3_greeted', 'a check only inside the started task'): 'decided',
            ('G3', 'sgcl::fixture::later_net::g3_joined_late', 'a check only inside the started task'): 'decided',
            # package 1135 (src/plain_read.cxx): T3, the steal's shape decided, the owner's own pop undecided
            ('T3', '(anonymous namespace)::steal', 'an element read before the claim'): 'decided',
            ('T3', '(anonymous namespace)::pop_own', 'an element read before the claim'): 'undecided',
            ('T3', '(anonymous namespace)::peek_then_claim', 'an element read before the claim'): 'decided',
            # review round 1: the claim through atomic_ref in every spelling, a lambda's body, the cell of a ring, a
            # reference bound to the element, an element of an element
            ('T3', '(anonymous namespace)::steal_paren', 'an element read before the claim'): 'decided',
            ('T3', '(anonymous namespace)::steal_brace', 'an element read before the claim'): 'decided',
            ('T3', '(anonymous namespace)::steal_named', 'an element read before the claim'): 'decided',
            ('T3', '(anonymous namespace)::steal_ctad', 'an element read before the claim'): 'decided',
            ('T3', '(anonymous namespace)::steal_in_lambda(Ring &, Ring &)::(lambda)::operator()',
             'an element read before the claim'): 'decided',
            ('T3', '(anonymous namespace)::cell_before', 'an element read before the claim'): 'decided',
            ('T3', '(anonymous namespace)::cell_by_reference', 'an element read before the claim'): 'undecided',
            ('T3', '(anonymous namespace)::grid_before', 'an element read before the claim'): 'decided',
            # package 1391 (src/relaxed_stores.cxx): T4, a store weaker than release that nothing ordered follows;
            # undecided where every such path calls a function the lint does not read
            ('T4', '(anonymous namespace)::link_alone', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::link_one_path', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::link_acquire_fence', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::link_then_release', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::links_fenced_next', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::link_return_before', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::link_throw_before', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::link_then_call', 'a store weaker than release unordered to the end'): 'undecided',
            ('T4', '(anonymous namespace)::push_acquire', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::slot_ref', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::swap_relaxed', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::link_marked', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::split_build_unfenced', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::skip_build_unfenced', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::link_in_lambda(List &, int)::(lambda)::operator()',
             'a store weaker than release unordered to the end'): 'decided',
            # package 1401: only a fence or a read-modify-write ends the search (DESIGN 1409 point 3); a call that may
            # throw before the fence, undecided; a temporary stored, a kind of its own
            ('T4', '(anonymous namespace)::link_then_seq_cst', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::link_then_assign', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::link_then_clear', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::link_then_free_store', 'a store weaker than release unordered to the end'): 'decided',
            ('T4', '(anonymous namespace)::link_then_throwing', 'a store weaker than release unordered to the end'): 'undecided',
            ('T4', '(anonymous namespace)::link_try_handler', 'a store weaker than release unordered to the end'): 'undecided',
            ('T4', '(anonymous namespace)::link_then_constructor', 'a store weaker than release unordered to the end'): 'undecided',
            ('T4', '(anonymous namespace)::link_then_new', 'a store weaker than release unordered to the end'): 'undecided',
            ('T4', '(anonymous namespace)::link_temporary', 'a temporary stored weaker than release'): 'decided',
            # package 1401 (src/counted.cxx, src/core/detail/collector.h, src/collector_walk.cxx): M3, M4, M5, T5
            ('M3', '(anonymous namespace)::global_list', 'a counted type in static storage'): 'decided',
            ('M3', '(anonymous namespace)::tls_text', 'a counted type in thread_local storage'): 'decided',
            ('M3', '(anonymous namespace)::global_holder', 'a counted type in static storage'): 'decided',
            ('M3', '(anonymous namespace)::WithStatic::shared', 'a counted type in static storage'): 'decided',
            ('M3', '(anonymous namespace)::static_local::s', 'a counted type in static storage'): 'decided',
            ('M3', '(anonymous namespace)::local_dies::v', 'the local of a call that never suspends'): 'decided',
            ('M3', '(anonymous namespace)::local_moved::v', 'the local of a call that never suspends'): 'undecided',
            ('M3', '(anonymous namespace)::local_swapped::v', 'the local of a call that never suspends'): 'undecided',
            ('M4', '(anonymous namespace)::across_vector::v', 'a local across a suspension'): 'decided',
            ('M4', '(anonymous namespace)::across_parameter::text', 'a parameter across a suspension'): 'decided',
            ('M4', '(anonymous namespace)::in_loop::s', 'a local across a suspension'): 'decided',
            ('M4', '(anonymous namespace)::unique_across::p', 'a local across a suspension'): 'decided',
            ('M5', '(anonymous namespace)::ArrayHolder::grown',
             'a managed array grown and shrunk while its holder lives'): 'decided',
            ('M5', '(anonymous namespace)::ArrayHolder::text',
             'a managed array grown and shrunk while its holder lives'): 'decided',
            ('M5', '(anonymous namespace)::ArrayHolder::built', 'a managed array grown outside its constructor'): 'undecided',
            ('M5', '(anonymous namespace)::Wrapped::lines',
             'a managed array grown and shrunk while its holder lives'): 'decided',
            ('M5', '(anonymous namespace)::ArrayHolder::swapped',
             'a managed array grown and shrunk while its holder lives'): 'decided',
            ('T5', 'sgcl::detail::Collector::walk_before_r3',
             'a collector\'s access a sanitizer sees, unordered for it'): 'decided',
            ('T5', 'sgcl::detail::Collector::walk_before_r4',
             'a collector\'s access a sanitizer sees, unordered for it'): 'decided',
            ('T5', 'sgcl::detail::Collector::check_before_r3',
             'a collector\'s access a sanitizer sees, unordered for it'): 'decided',
            ('T5', 'sgcl::detail::Collector::expire_cells',
             'a collector\'s access a sanitizer sees, unordered for it'): 'decided',
            # package 1149 (sgcl/fixture/across.hxx, src/across.cxx, src/across_defs.cxx, src/across_more.cxx): E7,
            # what E4 leaves out: (a) a throw of another unit, directly, through the unit's function, through a
            # header's inline function and through a third unit, a constructor's; a callee no unit holds the body of
            # undecided; (b) a throw a handler of another type lets through, here and across units
            ('E7', 'sgcl::fixture_e7::direct', 'a call of a function of another unit that throws'): 'decided',
            ('E7', 'sgcl::fixture_e7::through_unit', 'a call of a function of another unit that throws'): 'decided',
            ('E7', 'sgcl::fixture_e7::through_header', 'a call of a function of another unit that throws'): 'decided',
            ('E7', 'sgcl::fixture_e7::through_third', 'a call of a function of another unit that throws'): 'decided',
            ('E7', 'sgcl::fixture_e7::constructs', 'a call of a function of another unit that throws'): 'decided',
            ('E7', 'sgcl::fixture_e7::unseen', 'a call of a function no unit holds the body of'): 'undecided',
            ('E7', 'sgcl::fixture_e7::sibling', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_e7::sibling_through', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_e7::own_throw', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_e7::sibling_across', 'a call of a function of another unit that throws'): 'decided',
            ('E7', 'sgcl::fixture_e7::rethrows_past', 'a throw no handler catches'): 'decided',
            # fix round 1, D2: a summary cut at E7's bounds (another unit's hub of seventy dependencies, the unit's
            # own) decides nothing: undecided, not dropped
            ('E7', 'sgcl::fixture_e7::capped', 'a call of a function whose summary was cut'): 'undecided',
            ('E7', 'sgcl::fixture_e7::capped_here', 'a call of a function whose summary was cut'): 'undecided',
            # package 1481 (src/slots.cxx, src/slots_defs.cxx, src/slots_shared.hxx): E7's rethrown types, each slot
            # form both ways, the task walk, the table of std; a rethrow the tool cannot read stays a row
            ('E7', 'sgcl::fixture_slots::swept_mutant', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_slots::swept_unread', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_slots::local_escapes', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_slots::out_param_other', 'a call of a function of another unit that throws'): 'decided',
            ('E7', 'sgcl::fixture_slots::batched_other', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_slots::waited_other', 'a call of a function of another unit that throws'): 'decided',
            ('E7', 'sgcl::fixture_slots::waited_lonely', 'a call of a function of another unit that throws'): 'decided',
            ('E7', 'sgcl::fixture_slots::task_second', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_slots::task_untraced', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_slots::task_awaited_two', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_slots::task_across_other', 'a call of a function of another unit that throws'): 'decided',
            ('E7', 'sgcl::fixture_slots::started_uncaught', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_slots::keeps_thread', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_slots::chan_cancelled', 'a call of a function of another unit that throws'): 'decided',
            # fix round 1 (D2): the local a reference member binds holds any exception, decided, here and across units
            ('E7', 'sgcl::fixture_forms::gathered', 'a throw no handler catches'): 'decided',
            ('E7', 'sgcl::fixture_forms::collected', 'a call of a function of another unit that throws'): 'decided',
            # package 1270 (src/net/stores_net.cxx, sgcl/net/fixture_stores.hxx): G6, the stores of a state a function
            # of the library grows (decided), one only a public member or a public function grows (undecided), a
            # compare of the size seen; HeldLog and HeldInner, the header's stores case 30 reads under the header
            ('G6', 'sgcl::fixture::stores::State::pending', 'no size compare where it grows'): 'decided',
            ('G6', 'sgcl::fixture::stores::State::kept', 'its size compared where it grows'): 'decided',
            ('G6', 'sgcl::fixture::stores::State::sessions', 'no size compare where it grows'): 'decided',
            ('G6', 'sgcl::fixture::stores::State::through_reference', 'no size compare where it grows'): 'decided',
            ('G6', 'sgcl::fixture::stores::State::by_key', 'no size compare where it grows'): 'decided',
            ('G6', 'sgcl::fixture::stores::State::counted', 'its size compared where it grows'): 'decided',
            ('G6', 'sgcl::fixture::stores::Session::messages', 'no size compare where it grows'): 'decided',
            ('G6', 'sgcl::fixture::stores::Queue::items', 'no size compare where it grows'): 'decided',
            ('G6', 'sgcl::fixture::stores::registry::_names', 'no size compare where it grows'): 'undecided',
            ('G6', 'sgcl::fixture::stores::HeldLog::lines', 'no size compare where it grows'): 'undecided',
            ('G6', 'sgcl::fixture::stores::HeldInner::queue', 'no size compare where it grows'): 'decided',
            # package 1341: a store held through a state one level down, after another state reached it ten down
            ('G6', 'sgcl::fixture::stores::DeepStore::items', 'no size compare where it grows'): 'decided',
            # package 1583 (src/secret_codec.cxx): K6's kinds (what made the bytes a secret's) and answers
            ('K6', 'sgcl::fixture::k6_key', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_stored', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_line', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_named', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_seed_hex', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_later_text', 'bytes a secret form takes later'): 'decided',
            ('K6', 'sgcl::fixture::k6_later_copy', 'bytes a secret form takes later'): 'decided',
            ('K6', 'sgcl::fixture::k6_token', 'random bytes'): 'decided',
            ('K6', 'sgcl::fixture::k6_nonce', 'random bytes'): 'decided',
            ('K6', 'sgcl::fixture::k6_state', 'random bytes'): 'decided',
            ('K6', 'sgcl::fixture::k6_mac', 'a secret'): 'undecided',
            ('K6', 'sgcl::fixture::k6_ha1', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_response', 'a secret'): 'undecided',
            ('K6', 'sgcl::fixture::k6_initial', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_wrapped', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_seed', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_radix', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_stream', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_other_mark', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_handed_on', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_logged', 'a secret'): 'decided',
            ('K6', 'sgcl::fixture::k6_into', 'into a secret form'): 'decided',
        }
        check(all(named.get(k) == v for k, v in want.items()),
              'the escape codes\' kinds and answers: %s' % {k: named.get(k) for k, v in want.items() if named.get(k) != v})
        # K6 (package 1583): each row names its coder and the coder's kind
        coded = {r['name']: ' '.join(r['details']) for r in rows if r['code'] == 'K6'}
        for name, text in (('sgcl::fixture::k6_key', 'sgcl::encoding::base64::decode_to (encoding\'s codec)'),
                           ('sgcl::fixture::k6_seed_hex', 'sgcl::encoding::hex::encode (encoding\'s codec)'),
                           ('sgcl::fixture::k6_seed', 'sgcl::encoding::base32::decode_to (encoding\'s codec)'),
                           ('sgcl::fixture::k6_stream', 'sgcl::encoding::base64::encoder::write (encoding\'s codec)'),
                           ('sgcl::fixture::k6_radix', '(encoding\'s radix codec)'),
                           ('sgcl::fixture::k6_ha1', 'k6_write_hex (a table of its own)'),
                           ('sgcl::fixture::k6_initial', '(a table of its own)'),
                           ('sgcl::fixture::k6_wrapped', 'k6_b64 (a wrapper of a coder)'),
                           ('sgcl::fixture::k6_response', 'k6_decode_base64 (named as a coder)'),
                           ('sgcl::fixture::k6_handed_on', 'k6_check (a wrapper of a coder)'),
                           ('sgcl::fixture::k6_logged', 'k6_log (a wrapper of a coder)'),
                           ('sgcl::fixture::k6_into', "sgcl::encoding::base64::decode (encoding's codec)")):
            check(text in coded.get(name, ''), 'K6 of %s names %r: %s' % (name, text, coded.get(name)))
        # E7 (package 1149): a row across units names the function of the other unit and what it throws, through a
        # third unit too, a sibling's handler letting system_error through by its bases; the summaries' fields
        # stay in the driver
        across = {r['name']: ' '.join(r['details']) for r in rows if r['code'] == 'E7'}
        for name, text in (('sgcl::fixture_e7::through_third', 'sgcl::fixture_e7::throws_further throws std::runtime_error'),
                           ('sgcl::fixture_e7::through_header', 'sgcl::fixture_e7::throws_system throws std::system_error'),
                           ('sgcl::fixture_e7::sibling_across', 'throws std::system_error'),
                           ('sgcl::fixture_e7::unseen', 'no unit holds the body of sgcl::fixture_e7::nowhere'),
                           ('sgcl::fixture_e7::capped', 'the summary of sgcl::fixture_e7::hub was cut'),
                           ('sgcl::fixture_e7::capped_here', 'its summary was cut'),
                           # package 1481: a rethrow names the type its slot holds; one the walk cannot read stays
                           # "std::rethrow_exception", a task it cannot trace "a task's exception"
                           ('sgcl::fixture_slots::swept_mutant', 'throws std::rethrow_exception(std::runtime_error) past'),
                           ('sgcl::fixture_slots::swept_unread', 'throws std::rethrow_exception past'),
                           ('sgcl::fixture_slots::local_escapes', 'throw std::rethrow_exception, which'),
                           ('sgcl::fixture_slots::out_param_other',
                            "fill_other's parameter out throws std::rethrow_exception(std::runtime_error)"),
                           ('sgcl::fixture_slots::waited_lonely',
                            'sgcl::fixture_slots::LonelyWaiter::error throws std::rethrow_exception'),
                           ('sgcl::fixture_slots::task_untraced', "std::rethrow_exception(a task's exception)"),
                           ('sgcl::fixture_slots::task_across_other', 'throws std::rethrow_exception(std::runtime_error)'),
                           # package 1506: a thread's start throws std::system_error, a typed rethrow only past a
                           # throw; a test of the QuietWakes count lets run only while it is zero; a slot's rethrow
                           # keeps its typed form
                           ('sgcl::fixture_slots::started_uncaught', 'throws std::system_error past'),
                           ('sgcl::fixture_slots::keeps_thread', 'std::system_error'),
                           ('sgcl::fixture_slots::chan_cancelled', 'std::rethrow_exception(std::system_error)'),
                           ('sgcl::fixture_quiet::pool_quietly', 'throws std::system_error past'),
                           ('sgcl::fixture_quiet::far_workers_loudly',
                            'sgcl::fixture_quiet::FarWorkers::start_for throws std::rethrow_exception(std::system_error)'),
                           ('sgcl::fixture_quiet::far_pool_quietly',
                            'sgcl::fixture_quiet::FarPool::start throws std::system_error')):
            check(text in across.get(name, ''), 'E7 of %s names %r: %s' % (name, text, across.get(name)))
        check(not any('deps' in r or 'unseen' in r for r in rows), 'E7\'s dependencies stay in the driver')
        # U1 and G3 (package 1481): a row the join decides carries the way the body's unit printed; one it leaves
        # undecided names the function it waits for as a field (the review of 1467's O2), never only in its detail
        u1 = {(r['name'], r['line']): r for r in rows if r['code'] == 'U1'}
        joined = [r for (n, _), r in u1.items() if n == 'bindings_joined_bind']
        check(len(joined) == 2 and all(r['answer'] == 'decided' and r.get('waits') for r in joined) and
              any('sgcl::fixture::Joined::join_bind calls sgcl::fixture::Joined::bind makes a' in ' '.join(r['details'])
                  for r in joined),
              'U1 joins the way of the unit that holds the body: %s' % [(r['details'], r.get('waits')) for r in joined])
        waiting = sorted((r['line'], r.get('waits')) for (n, _), r in u1.items() if n == 'bindings_joined_unseen')
        check([w for _, w in waiting] == ['sgcl::fixture::Joined::elsewhere', 'sgcl::fixture::Joined::join_cycle'],
              'U1 names the body it waits for, past the unit that holds the first: %s' % waiting)
        check(not any(n == 'bindings_joined_none' for n, _ in u1), 'U1: a body whose unit reaches no binding drops the row')
        # package 1506: a body of another unit taking the object as const void*: its unit's walk drops the row where it
        # reaches no binding, and names the body it waits for where it hands the address on
        check(not any(n == 'sgcl::fixture::UntypedPlaced' for n, _ in u1), 'U1: a void pointer\'s walk with no binding drops the row')
        far = [r.get('waits') for (n, _), r in u1.items() if n == 'sgcl::fixture::UntypedFar']
        check(far == ['sgcl::fixture::elsewhere_untyped'], 'U1 waits past a void pointer\'s unit: %s' % far)
        check(not any('waits_link' in r or 'u1_reach' in r or 'g3_start' in r for r in rows),
              'the join\'s keys stay in the driver')
        # W7 (package 1437): the two ssh shapes of 307442f92 name their whole way, the four functions of the refused
        # write across src/locks.cxx and src/locks_defs.cxx and in the unit that holds _start_out's body, the close
        # under the channel's own lock; the places stand in `why`; the summaries' fields stay in the driver
        locks = {r['name']: (' '.join(r['details']), {i.get('kind') for i in r.get('items', [])},
                             ' '.join(i.get('why', '') for i in r.get('items', [])))
                 for r in rows if r['code'] == 'W7'}
        refused = ('which takes it again: Conn::post -> Conn::_flush_now -> Conn::_start_out -> Conn::_out_done -> '
                   'Conn::fail_with')
        for name, text, kind, why in (
                ('sgcl::fixture_w7::close_task', refused,
                 'a call of a function of another unit that takes the member again', 'held from src/locks.cxx:'),
                ('sgcl::fixture_w7::post_eof', refused, 'a call that takes the member again',
                 'taken again at sgcl/fixture/locks.hxx:'),
                ('sgcl::fixture_w7::run', 'under sgcl::fixture_w7::Channel::m, calls Conn::close_channel, which takes '
                 'it again: Conn::close_channel', 'a call that takes the member again', 'held from src/locks.cxx:'),
                ('sgcl::fixture_w7::through_a_lambda', 'which takes it again: a lambda in through_a_lambda -> '
                 'Conn::close_channel', 'a call that takes the member again', ''),
                ('sgcl::fixture_w7::two_channels', 'a second guard on it',
                 'a second guard on the same member in the body', ''),
                ('sgcl::fixture_w7::writes_twice', 'under sgcl::fixture_w7::Writer::w, calls takes_w, which takes it '
                 'again: takes_w', 'a call that takes the member again', '')):
            got = locks.get(name, ('', set(), ''))
            check(text in got[0] and got[1] == {kind} and why in got[2],
                  'W7 of %s names %r, kind %r, why %r: %s' % (name, text, kind, why, got))
        check(not any('w7deps' in r or 'w7key' in r for r in rows), 'W7\'s dependencies stay in the driver')
        # W4 (package 1149, fix round 1): a noexcept lambda read where it stands and where a body calls it gives one
        # row with one detail
        lam = [r for r in rows if r['code'] == 'W4' and r['file'] == 'src/wakes.cxx' and
               any('fixture_w3::noexcept_lambda(' in d for d in r['details'])]
        check(len(lam) == 1 and len(lam[0]['details']) == 1,
              'W4 lists a noexcept lambda called directly once: %s' % [(r['line'], r['details']) for r in lam])
        # no place (`file:line`) in an escape row's details: progress_check matches a finding by code, file and
        # details, and a line added above must not make it new (the places stand in 'why')
        placed = [d for r in escape for d in r['details'] if re.search(r'[\w/]\.(cxx|hxx|h|cpp):\d+', d)]
        check(not placed, 'no escape row carries a file:line in its details: %s' % placed)
        print('1c. %d rows of the escape codes, each with its name, kind and answer' % len(escape))
        # DESIGN 1052: every one of the seven codes has its rows, and H4 and H5 a field naming the handle
        seven = collections.Counter(r['code'] for r in escape if r['code'] in SEVEN)
        check(set(seven) == SEVEN, 'each of the seven codes of DESIGN 1052 gives rows: %s' % dict(seven))
        print('1d. the seven codes of DESIGN 1052: %s' % ', '.join('%s=%d' % (c, seven[c]) for c in sorted(seven)))
        # DESIGN 1076: every new code has its rows; R3's call handing the maker's word to TwoCore::arm, a function of
        # src/two.cxx, stands from src/two_user.cxx through the {"timer_keep":...} line of src/two.cxx (its field via)
        two = collections.Counter(r['code'] for r in escape if r['code'] in TWO)
        check(set(two) == TWO, 'each code of DESIGN 1076 gives rows: %s' % dict(two))
        via = [r for r in escape if r['code'] == 'R3' and r.get('via')]
        check([(r['file'], r['via']) for r in via] == [('sgcl/fixture/two.hxx', 'sgcl::fixture::detail::TwoCore::arm/2#0')],
              'R3 keeps the call whose callee another unit holds: %s' % [(r['file'], r.get('via')) for r in via])
        check(not any(r['code'] == 'V12' and r['name'] in ('sgcl::fixture::two_raw', 'sgcl::fixture::two_bytes',
                                                           'sgcl::fixture::two_c_api') for r in escape),
              'V12 leaves out a byte buffer, a pointer with its length and a C API\'s signature')
        # R3 a gate code for its decided rows alone (DESIGN 1076, the coordinator's word on the review's O3): the
        # undecided put_unknown is information, the decided rows new; a decided row only a road of package 1459
        # finds (src/roads_callables.cxx) is a road's, information until read
        r3 = {r['name']: (r['answer'], r['state']) for r in escape if r['code'] == 'R3'}
        check(r3.get('sgcl::fixture::R3Pool::put_unknown') == ('undecided', 'info') and
              all(s == ('road' if n.startswith('sgcl::fixture_roads::') and n != 'sgcl::fixture_roads::Ticker::start_written'
                        else 'NEW') for n, (a, s) in r3.items() if a == 'decided'),
              'R3 is a gate code for its decided rows, an undecided one information: %s' % r3)
        check(not any(r['code'] == 'R4' and r['name'] == 'sgcl::fixture::r4_noexcept' for r in escape),
              'R4 gives no throw in a noexcept function (E4\'s)')
        check(not any(r['code'] == 'R4' and r['name'] == 'sgcl::fixture::r4_own_method' for r in escape),
              'R4 gives no throw for a method of the open object itself (package 1275)')
        print('1e. the codes of DESIGN 1076: %s; R3 through another unit: %d' % (
            ', '.join('%s=%d' % (c, two[c]) for c in sorted(two)), len(via)))
        # package 1084: every new code has its rows; V12 leaves out a copy counted by another number; X3's row of a
        # field another unit writes (src/later_user.cxx's {"field_written":...}) is dropped, as is G4's undecided
        # parameter where a unit gives it (Places::enter_address, whose call lies in this unit)
        later = collections.Counter(r['code'] for r in escape if r['code'] in LATER)
        check(set(later) == LATER, 'each code of package 1084 gives rows: %s' % dict(later))
        check(not any(r['code'] == 'V12' and r['name'] == 'sgcl::fixture::later_raw_copy' for r in escape),
              'V12 leaves out a pointer copied by a count that is not its text\'s')
        check(not any(r['code'] == 'X3' and r['file'] == 'src/later_shared.hxx' for r in escape),
              'X3 gives no row of a field another unit of the run writes')
        check(not any(r['code'] == 'G4' and 'enter_address' in ' '.join(r['details']) and r['answer'] == 'undecided'
                      for r in escape),
              'G4 gives no undecided row of a parameter a call of the run gives')
        # package 1341: X3 names a field's writers by name, not in the order of their declarations' addresses, which
        # differs from run to run (serve() is declared before close() and drain(), so that order is not the names')
        drops = [i.get('why', '') for r in escape if r['code'] == 'X3' for i in r.get('items', [])
                 if i.get('name') == 'sgcl::fixture::LaterState::drops']
        check(drops == ['requests is written by sgcl::fixture::LaterState::close, sgcl::fixture::LaterState::serve; '
                        'drops by sgcl::fixture::LaterState::drain, sgcl::fixture::LaterState::serve'],
              'X3 names the writers of a field in the order of their names: %s' % drops)
        print('1f. the codes of package 1084: %s' % ', '.join('%s=%d' % (c, later[c]) for c in sorted(later)))
        # package 1135: T3's rows are the functions that read before their claim (round 1: a claim through atomic_ref
        # in parentheses, braces or a named one, a lambda's body, a member of an element, a reference bound to the
        # element, an element of an element), none of those that do not (a copy after the claim, in a lambda too,
        # atomic_ref's load before it, no compare-exchange, a claim of another object, a cell or a grid read after)
        plain = sorted({r['name'] for r in escape if r['code'] == 'T3'})
        check(plain == sorted(['(anonymous namespace)::peek_then_claim', '(anonymous namespace)::pop_own',
                               '(anonymous namespace)::steal', '(anonymous namespace)::steal_paren',
                               '(anonymous namespace)::steal_brace', '(anonymous namespace)::steal_named',
                               '(anonymous namespace)::steal_ctad',
                               '(anonymous namespace)::steal_in_lambda(Ring &, Ring &)::(lambda)::operator()',
                               '(anonymous namespace)::cell_before', '(anonymous namespace)::cell_by_reference',
                               '(anonymous namespace)::grid_before']),
              'T3 lists the reads before the claim and nothing else: %s' % plain)
        print('1g. the code of package 1135: T3=%d' % sum(1 for r in escape if r['code'] == 'T3'))
        # package 1391: T4's rows are the stores weaker than release with a path to the end that nothing ordered
        # follows (the two range builds of the tree with their fence taken out among them: two links of split_list's,
        # one of skip_list's), none of those a release fence or an acq_rel or seq_cst operation follows on every path
        # (in the same turn of a loop too), none of a null, of a release store, of an order that is no constant, and
        # none of the two range builds as the tree has them
        relaxed = collections.Counter(r['name'] for r in escape if r['code'] == 'T4')
        check(relaxed == collections.Counter({
                  '(anonymous namespace)::link_alone': 1, '(anonymous namespace)::link_one_path': 1,
                  '(anonymous namespace)::link_acquire_fence': 1, '(anonymous namespace)::link_then_release': 1,
                  '(anonymous namespace)::links_fenced_next': 1, '(anonymous namespace)::link_return_before': 1,
                  '(anonymous namespace)::link_throw_before': 1, '(anonymous namespace)::link_then_call': 1,
                  '(anonymous namespace)::push_acquire': 1, '(anonymous namespace)::slot_ref': 1,
                  '(anonymous namespace)::swap_relaxed': 1, '(anonymous namespace)::link_marked': 1,
                  '(anonymous namespace)::split_build_unfenced': 2, '(anonymous namespace)::skip_build_unfenced': 1,
                  '(anonymous namespace)::link_in_lambda(List &, int)::(lambda)::operator()': 1,
                  # package 1401: a seq_cst store, `=`, clear() and std's free store end no search; a call that may
                  # throw before the fence; a temporary stored
                  '(anonymous namespace)::link_then_seq_cst': 1, '(anonymous namespace)::link_then_assign': 1,
                  '(anonymous namespace)::link_then_clear': 1, '(anonymous namespace)::link_then_free_store': 1,
                  '(anonymous namespace)::link_then_throwing': 1, '(anonymous namespace)::link_try_handler': 1,
                  '(anonymous namespace)::link_temporary': 1,
                  # its review's F4: a construction or a new-expression that may throw before the fence
                  '(anonymous namespace)::link_then_constructor': 1, '(anonymous namespace)::link_then_new': 1}),
              'T4 lists the stores nothing ordered follows and nothing else: %s' % dict(relaxed))
        marked = [r for r in escape if r['code'] == 'T4' and r['state'] == 'marked']
        check([r['name'] for r in marked] == ['(anonymous namespace)::link_marked'],
              'T4\'s marked row is the one its mark covers: %s' % [r['name'] for r in marked])
        print('1h. the code of package 1391: T4=%d' % sum(relaxed.values()))
        # package 1401: M1 and M2 read a counted member as counted (no row of it; a row beside one names it), and
        # the four codes list what their fixtures expect and nothing else
        m1 = {d for r in rows if r['code'] == 'M1' and r['file'] == 'src/counted.cxx' for d in r['details']}
        check(any('CountedRecord::mixed' in d and 'counted beside it:' in d and 'Mixed::counted' in d for d in m1) and
              any('CountedRecord::holding' in d and 'holding std::vector<int' in d for d in m1) and
              # a std container of counted ones, a counted container of plain ones, a wrapped prose line's `counted:`
              # (F1, F2, F9 of package 1401's review)
              any('CountedRecord::nested' in d for d in m1) and any('CountedRecord::by_key' in d for d in m1) and
              any('CountedRecord::strings' in d and ' holding ' in d for d in m1) and
              any('CountedRecord::prose' in d for d in m1) and
              not any('::items' in d or '::text' in d or '::array' in d or '::own ' in d or '::fixed_counted' in d
                      for d in m1),
              'M1 reads the counted members as counted and names one beside a plain one: %s' % sorted(m1))
        m2 = [d for r in rows if r['code'] == 'M2' and r['file'] == 'src/counted.cxx' for d in r['details']]
        check(len(m2) == 1 and 'counted in it:' in m2[0], 'M2 names the counted member of a fixed object: %s' % m2)
        counted = collections.Counter((r['code'], r['name']) for r in escape if r['code'] in COUNTED)
        check(counted == collections.Counter({
                  ('M3', '(anonymous namespace)::global_list'): 1, ('M3', '(anonymous namespace)::tls_text'): 1,
                  ('M3', '(anonymous namespace)::global_holder'): 1, ('M3', '(anonymous namespace)::static_local::s'): 1,
                  ('M3', '(anonymous namespace)::WithStatic::shared'): 1,  # its definition alone (F8)
                  ('M3', '(anonymous namespace)::local_dies::v'): 1, ('M3', '(anonymous namespace)::local_moved::v'): 1,
                  ('M3', '(anonymous namespace)::local_swapped::v'): 1,
                  ('M3', '(anonymous namespace)::in_lambda()::(lambda)::operator()::s'): 1,
                  ('M4', '(anonymous namespace)::across_vector::v'): 1,
                  ('M4', '(anonymous namespace)::across_parameter::text'): 1,
                  ('M4', '(anonymous namespace)::in_loop::s'): 1, ('M4', '(anonymous namespace)::unique_across::p'): 1,
                  ('M5', '(anonymous namespace)::ArrayHolder::grown'): 1,
                  ('M5', '(anonymous namespace)::ArrayHolder::built'): 1,
                  ('M5', '(anonymous namespace)::ArrayHolder::text'): 1, ('M5', '(anonymous namespace)::Wrapped::lines'): 1,
                  ('M5', '(anonymous namespace)::ArrayHolder::swapped'): 1,
                  # G6's growths (src/net/stores_net.cxx, sgcl/net/fixture_stores.hxx), never shrunk: undecided
                  ('M5', 'sgcl::fixture::stores::HeldLog::lines'): 1, ('M5', 'sgcl::fixture::stores::HeldInner::queue'): 1,
                  ('M5', 'sgcl::fixture::stores::Session::messages'): 1, ('M5', 'sgcl::fixture::stores::Queue::items'): 1,
                  ('M5', 'sgcl::fixture::stores::State::pending'): 1, ('M5', 'sgcl::fixture::stores::State::kept'): 1,
                  ('M5', 'sgcl::fixture::stores::State::through_reference'): 1,
                  ('M5', 'sgcl::fixture::stores::State::counted'): 1, ('M5', 'sgcl::fixture::stores::State::buffer'): 1,
                  ('M5', 'sgcl::fixture::stores::DeepStore::items'): 1,
                  ('T5', 'sgcl::detail::Collector::walk_before_r3'): 4, ('T5', 'sgcl::detail::Collector::walk_before_r4'): 6,
                  ('T5', 'sgcl::detail::Collector::check_before_r3'): 1,
                  ('T5', 'sgcl::detail::Collector::expire_cells'): 1}),
              'the codes of package 1401 list their fixtures\' rows and nothing else: %s' % dict(counted))
        print('1i. the codes of package 1401: %s' % ', '.join(
            '%s=%d' % (c, sum(n for (k, _), n in counted.items() if k == c)) for c in sorted(COUNTED)))

        # 2. frozen by the baseline
        code, text, _ = run(root, cdb, tool, '--update-baseline')
        check(code == 0, 'the baseline is written (exit %d)\n%s' % (code, text))
        check(not any(r.split('\t')[0] in ESCAPE - GATE for r in open(os.path.join(root, 'baseline.txt'),
                                                                      encoding='utf-8')
                      if not r.startswith('#')),
              'the escape codes, information, write no baseline row')
        frozen = collections.Counter(r.split('\t')[0] for r in open(os.path.join(root, 'baseline.txt'), encoding='utf-8')
                                     if not r.startswith('#'))
        check(frozen['V11'] >= 1 and frozen['R3'] >= 1, 'V11 and R3, gate codes (DESIGN 1071), are frozen: %s' % {
            c: frozen[c] for c in ('V11', 'R3')})
        check(not any('no call shows' in r for r in open(os.path.join(root, 'baseline.txt'), encoding='utf-8')),
              'an undecided R3 row, information, writes no baseline row')
        code, text, rows = run(root, cdb, tool)
        check(code == 0, 'a run with every gate finding baselined exits 0 (got %d)\n%s' % (code, text))
        check(not [r for r in rows if r['state'] == 'NEW'], 'no NEW finding after the baseline')
        baselined = sum(1 for r in rows if r['state'] == 'baselined')
        print('2. %d findings baselined' % baselined)

        # 2b. a row's owner note (DESIGN 1042): a fourth field, no part of the entry, kept by --update-baseline once
        # per row (a key may stand on several rows: the notes are a multiset); the rows without one counted
        bl = os.path.join(root, 'baseline.txt')
        with open(bl, encoding='utf-8') as f:
            lines = f.read().split('\n')
        rows_of = collections.Counter(l for l in lines if l and not l.startswith('#'))
        twin = next((l for l, n in rows_of.items() if n >= 2), None)
        check(twin is not None, 'the fixtures\' baseline holds a key on two rows')
        first = lines.index(twin)
        noted = lines[first] + '\t# DESIGN 1042: the fixture\'s owner'
        lines[first] = noted
        with open(bl, 'w', encoding='utf-8') as f:
            f.write('\n'.join(lines))
        total = sum(1 for l in lines if l and not l.startswith('#'))
        code, text, _ = run(root, cdb, tool)
        check(code == 0 and ('rules_lint: %d of %d baseline rows without an owner note' % (total - 1, total)) in text,
              'a noted row still matches, the rows without a note counted, its twin among them (exit %d)\n%s' % (
                  code, text))
        code, text, _ = run(root, cdb, tool, '--update-baseline')
        with open(bl, encoding='utf-8') as f:
            kept = f.read().split('\n')
        check(code == 0 and kept.count(noted) == 1 and kept.count(twin) == rows_of[twin] - 1,
              '--update-baseline keeps the note on one row of the key, its twin without (exit %d)' % code)
        print('2b. an owner note kept by --update-baseline on one of %d rows of its key; %d of %d rows without one' % (
            rows_of[twin], total - 1, total))

        # 3. lines inserted above: the baseline holds
        bytes_cxx = os.path.join(root, 'src', 'bytes.cxx')
        edit(bytes_cxx, lambda t: t.replace('using namespace sgcl;', '\n\n\nusing namespace sgcl;', 1))
        code, text, rows = run(root, cdb, tool)
        check(code == 0, 'lines inserted above the findings keep them baselined (exit %d)\n%s' % (code, text))
        print('3. lines inserted above: exit %d' % code)

        # 4. a new finding
        added = '    fixture_secure_zero(to, n);\n    std::memmove(from == to ? to : to + 1, to, n);'
        edit(bytes_cxx, lambda t: t.replace('    fixture_secure_zero(to, n);', added))
        code, text, rows = run(root, cdb, tool)
        new = [(r['code'], r['file']) for r in rows if r['state'] == 'NEW']
        check(code == 1 and new == [('B1', 'src/bytes.cxx')],
              'one new B1 fails the run (exit %d, new %s)' % (code, new))
        edit(bytes_cxx, lambda t: t.replace('\n    std::memmove(from == to ? to : to + 1, to, n);', ''))
        print('4. a new finding: exit %d, %s' % (code, new))

        # 5. marks that cover nothing, or have no reason
        algorithms = os.path.join(root, 'src', 'algorithms.cxx')
        stale = 'using namespace sgcl;  // rules-lint: ok stale'
        edit(algorithms, lambda t: t.replace('using namespace sgcl;', stale, 1))
        code, text, _ = run(root, cdb, tool)
        check(code == 1 and 'src/algorithms.cxx' in text and 'no finding on its line' in text,
              'a mark with no finding fails the run (exit %d)\n%s' % (code, text))
        edit(algorithms, lambda t: t.replace('  // rules-lint: ok stale', '', 1))
        marks = os.path.join(root, 'src', 'marks.cxx')
        edit(marks, lambda t: t.replace('// rules-lint: ok a fixture of a mark on the comment line above',
                                        '// rules-lint: ok', 1))
        code, text, _ = run(root, cdb, tool)
        check(code == 1 and 'without a reason' in text, 'a mark without a reason fails the run (exit %d)\n%s' % (
            code, text))
        edit(marks, lambda t: t.replace('    // rules-lint: ok\n',
                                        '    // rules-lint: ok a fixture of a mark on the comment line above\n', 1))
        print('5. marks: checked')

        # 6. a fix leaves its entry to --update-baseline, without failing
        edit(bytes_cxx, lambda t: re.sub(r'\n    std::memset\(to, 0, n\);[^\n]*', '', t, count=1))
        code, text, _ = run(root, cdb, tool)
        check(code == 0 and 'nothing any more' in text, 'a fixed finding is reported, not failed (exit %d)\n%s' % (
            code, text))
        print('6. a fixed finding: exit %d' % code)

        # 7. a unit the tool cannot read fails the run with 2, whatever else it finds
        broken = os.path.join(root, 'src', 'broken.cxx')
        with open(broken, 'w') as f:
            f.write('int broken() { return undefined_name; }\n')
        with open(os.path.join(cdb, 'compile_commands.json')) as f:
            entries = json.load(f)
        entries.append({'directory': root, 'file': broken,
                        'arguments': ['c++', '-std=gnu++20', '-c', broken, '-o', broken + '.o']})
        with open(os.path.join(cdb, 'compile_commands.json'), 'w') as f:
            json.dump(entries, f)
        code, text, _ = run(root, cdb, tool)
        check(code == 2 and 'unit failed' in text and 'broken.cxx' in text,
              'a unit that does not compile exits 2 (got %d)\n%s' % (code, text))
        print('7. a broken unit: exit %d' % code)

        changed_cases(os.path.realpath(scratch), tool)
        if plugin_compiler():
            plugin_cases(os.path.realpath(scratch), tool, plugin)
        else:
            skipped.append('18-23 (no %s/bin/clang++)' % LLVM)
            print('18-23. SKIP: no %s/bin/clang++, the plugin cases not run' % LLVM)
        sim_cases(os.path.realpath(scratch), tool)
        memo_cases(os.path.realpath(scratch), tool)
        shared_list_case()
    finally:
        if not a.keep:
            shutil.rmtree(scratch, ignore_errors=True)

    if failures:
        print('%d check(s) failed' % len(failures))
        return 1
    if skipped:
        print('all checks passed, %d skipped: %s' % (len(skipped), ', '.join(skipped)))
    else:
        print('all checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
