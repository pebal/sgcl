# The tools' own tests. lint_handles (tools/lint_handles.py, DESIGN 448, 617):
# a positive and a negative sample of every finding kind in every form the
# tree writes its namespaces in (sgcl::inline v1, inline namespace v1,
# sgcl::v1::, sgcl::, aliases, using-declarations and -directives), read
# with the tree's library; and a tree it cannot read stops it with status 2
# instead of 0 findings. The tree is the one the test lies in. Run alone:
# ctest -R lint_handles
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME lint_handles_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/lint_handles_test.py)
    set_tests_properties(lint_handles_test PROPERTIES LABELS tools TIMEOUT 300)
endif()

# lint_docs (tools/lint_docs.py, DESIGN 793, 796): the rules of the pages of
# the families, a passing scratch tree of every kind of page and one copy of
# it per mistake, each of which the tool must report exactly; a tree without
# sgcl/ stops it with status 2. Run alone: ctest -R lint_docs
if(Python3_Interpreter_FOUND)
    add_test(NAME lint_docs_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/lint_docs_test.py)
    set_tests_properties(lint_docs_test PROPERTIES LABELS tools TIMEOUT 300)
endif()

# drop_unclosed (tools/drop_unclosed.py, DESIGN 1275): the list of the types
# the drop harness covers, read from a scratch tree of headers (each form it
# takes and each it leaves), its check against a table (a missing row, a stale
# one, two of one type), and the tree's own table against the tree's list:
# a public type with close() or a stop, or a public function returning a
# channel, that enters the library without a row in tests/drop/table.cpp
# fails here. Run alone: ctest -R drop_unclosed
if(Python3_Interpreter_FOUND)
    add_test(NAME drop_unclosed_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/drop_unclosed_test.py)
    # The timeout is a net, not a measure: the test takes 3.3 to 4.2 s of one
    # core's CPU time (2026-11-12, nearly all the real tree's check), and the
    # worst wall time seen for the same work under load was 2.6 times its CPU
    # time (158 s for 60 s at a load average of 55 on 24 cores). 120 s is 30
    # times the CPU time, over 10 times that worst ratio; a run that needs it
    # is a defect of the script (a walk gone quadratic again), not load.
    set_tests_properties(drop_unclosed_test PROPERTIES LABELS tools TIMEOUT 120)
endif()

# secret_surface (tools/secret_surface.py, package 1271): the list of the
# public functions of crypto, compress and office that return, read or keep a
# secret, read from a scratch tree of headers (each form it takes and each it
# leaves, its two lists of exceptions), its check against a table, and the
# tree's own table (tests/crypto/secret_surface.cpp) against the tree's list:
# such a function that enters the library without a row fails here. Skipped
# (77) without libclang. Run alone: ctest -R secret_surface
if(Python3_Interpreter_FOUND)
    add_test(NAME secret_surface_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/secret_surface_test.py)
    # A net, not a measure: two parses of the modules' headers, about 5 s of
    # one core each (2026-11-12); 120 s is twelve times both
    set_tests_properties(secret_surface_test PROPERTIES LABELS tools TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# rules_lint (tools/rules_lint.py and its clang tool, DESIGN 641): the
# fixtures of tests/tools/rules_lint/fixtures, each line marked with the
# findings it must give or none, then the baseline and the marks of the
# driver. Skipped with a message when there is no LLVM to build the tool with
# (Homebrew's, or $LLVM). Run alone: ctest -R rules_lint. The whole run took
# 251 s at -j 8 under a load of 10 to 20 (DESIGN 1285), so the cap leaves room
# above that
if(Python3_Interpreter_FOUND)
    add_test(NAME rules_lint_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/rules_lint_test.py)
    set_tests_properties(rules_lint_test PROPERTIES LABELS tools TIMEOUT 1200 SKIP_RETURN_CODE 77)
endif()

# peer_stores_test (package 1270): every store rules_lint G6 lists over the
# library's units has a row in its module's table of peer stores
# (tests/<module>/peer_stores.cpp), every row a G6 row, and a module without
# a table is one the test names as owed. It runs the lint over the library's
# units (about 5 minutes at -j 4); skipped without LLVM, as rules_lint_test
if(Python3_Interpreter_FOUND)
    add_test(NAME peer_stores_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/peer_stores_test.py)
    set_tests_properties(peer_stores_test PROPERTIES LABELS tools TIMEOUT 1800 SKIP_RETURN_CODE 77)
endif()

# rules_lint_changed (DESIGN 746): the rules lint over the units the branch
# touches since it left conservative-stack (git merge-base HEAD
# conservative-stack, the uncommitted changes included), the changed headers
# mapped to their units by the dependency information of this build
# directory. A new finding fails it, printed as `path:line: error: rules-lint
# CODE ...`; a baselined or marked one is a warning. Not in ALL: the build
# wrapper runs `cmake --build <dir> --target rules_lint_changed` after a
# build. Without LLVM the driver says so and exits 77.
if(Python3_Interpreter_FOUND)
    add_custom_target(rules_lint_changed
        COMMAND sh -c [[base=$(git merge-base HEAD conservative-stack) || { echo "rules_lint_changed: no merge base of HEAD and conservative-stack" >&2; exit 2; }; exec "$0" -I tools/rules_lint.py --changed "$base" --build "$1"]]
            ${Python3_EXECUTABLE} ${PROJECT_BINARY_DIR}
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
        USES_TERMINAL
        VERBATIM)
endif()

# rules_lint_tool (DESIGN 924): the rules lint's clang tool and its compiler
# plugin built by tools/rules_lint/build.sh, as the driver and the configure
# build them (kept under $TMPDIR/sgcl-rules-lint/ by the hash of the source, of
# build.sh and of the LLVM version: a second build costs nothing), so that a
# reviewer builds them through the project's build wrapper:
# sh .agent/handoff/with_slot.sh cmake --build <dir> --target rules_lint_tool.
# Each prints the path of its binary. Not in ALL; without LLVM build.sh says
# so and exits 77, which fails the target.
add_custom_target(rules_lint_tool
    COMMAND sh ${PROJECT_SOURCE_DIR}/tools/rules_lint/build.sh
    COMMAND sh ${PROJECT_SOURCE_DIR}/tools/rules_lint/build.sh --plugin
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
    USES_TERMINAL
    VERBATIM)

# gcc_check (tools/gcc_check.py, DESIGN 737): a scratch tree of a clean
# public header, one with a known warning and a known error, and a header of
# detail the check never compiles alone; the findings exactly, the clean
# header alone, the baseline and its hold over inserted lines, a new finding,
# a fixed one, a compiler that does not exist. Skipped with a message when
# there is no GCC (/opt/homebrew/bin/g++-16, $SGCL_GCC or a g++-NN on the
# PATH). Run alone: ctest -R gcc_check
if(Python3_Interpreter_FOUND)
    add_test(NAME gcc_check_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/gcc_check_test.py)
    set_tests_properties(gcc_check_test PROPERTIES LABELS tools TIMEOUT 300 SKIP_RETURN_CODE 77)
endif()

# inline_audit (tools/inline_audit.py, DESIGN 664): the bodies of a scratch
# tree listed, and every argument it must refuse refused with status 2 and
# no file changed (an output under sgcl/ or src/, the arguments in the wrong
# order, a file that is not its own list). Run alone: ctest -R inline_audit
if(Python3_Interpreter_FOUND)
    add_test(NAME inline_audit_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/inline_audit_test.py)
    set_tests_properties(inline_audit_test PROPERTIES LABELS tools TIMEOUT 300 SKIP_RETURN_CODE 77)
endif()

# shared_exports (tools/shared_exports.py, DESIGN 664): a hidden function of
# a scratch tree found from the tree and from a directory with an sgcl/ of
# its own; a tree with no header, or none that declares a function, or a
# library object named and not built (DESIGN 1291), an error. Run alone:
# ctest -R shared_exports_test
if(Python3_Interpreter_FOUND)
    add_test(NAME shared_exports_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/shared_exports_test.py)
    set_tests_properties(shared_exports_test PROPERTIES LABELS tools TIMEOUT 300 SKIP_RETURN_CODE 77)
endif()

# layout_asserts (tools/layout_asserts.py --check, DESIGN 571 point 3, 664):
# every header's layout asserts as the record layouts of arm64 and x86-64
# give them today, so a layout changed with its asserts deleted by hand
# (sgcl/txt/markdown.h after c915d26ec) fails here. A clang on Apple only:
# the tool dumps both targets with -arch. It runs the build's compiler with
# the build's flags (SGCL_TOOL_CXX_FLAGS: under tools/brew_clang.cmake the
# system's libc++, DESIGN 750). About 20 s. Run alone: ctest -R layout_asserts
if(Python3_Interpreter_FOUND AND APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_test(NAME layout_asserts_check
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/layout_asserts.py ${PROJECT_SOURCE_DIR} --check
            --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
    set_tests_properties(layout_asserts_check PROPERTIES LABELS tools TIMEOUT 600)
endif()

# lint_shared_ptr (tools/lint_shared_ptr.py, DESIGN 666, 680, 695): no
# std::shared_ptr, std::weak_ptr, std::make_shared, std::allocate_shared or
# std::enable_shared_from_this in sgcl/, src/ and tests/ outside the to_shared
# interop of tracked_ptr.h and box_ptr.h and, in tests/, the uses marked
# `// std-shared: <what it checks>` (a test of the library against std);
# benchmarks/ is not read. lint_shared_ptr_test holds the tool to a scratch
# tree of every form it must report or pass over; lint_shared_ptr runs it over
# sgcl/, src/ and tests/.
# Run alone: ctest -R lint_shared_ptr
if(Python3_Interpreter_FOUND)
    add_test(NAME lint_shared_ptr_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/lint_shared_ptr_test.py)
    set_tests_properties(lint_shared_ptr_test PROPERTIES LABELS tools TIMEOUT 300)
    add_test(NAME lint_shared_ptr
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/lint_shared_ptr.py --root ${PROJECT_SOURCE_DIR} sgcl src tests)
    set_tests_properties(lint_shared_ptr PROPERTIES LABELS tools TIMEOUT 300)
endif()

# progress_check (tools/progress_check.py, DESIGN 747): three scratch git
# repositories (a commit, uncommitted changes and an untracked file; a
# header's comment alone; a comment in src/ alone) against the progress files
# of tests/tools/progress_check/: a complete file, 12.7 missing, an AB: line
# without peak memory, a FIXES: without its OLDCODE:, a header touched without
# COMPILE:, AB: none: where no hot path is touched; variants of the complete
# file, the --lint-json step and the bad calls; `untested` on the SIMD: line
# of an x86 function, refused for arm64 and an unplaced spelling, the tree's
# own target macros (one defined per architecture in an #if pair unplaced;
# every way a macro's definitions may differ or hide, each unplaced, beside its
# x86-only form, placed), and the --x86-targets list with a file it cannot
# read (DESIGN 1445); a diff adding a std hash table and libc byte calls,
# where n/a of 12.2 and 12.13 is refused, G2 rows refuting n/a of 12.3,
# reasons that name nothing, and the build service's requests held to the
# answers of a scratch queue (--queue; DESIGN 1461). Run alone:
# ctest -R progress_check
if(Python3_Interpreter_FOUND)
    add_test(NAME progress_check_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/progress_check_test.py)
    set_tests_properties(progress_check_test PROPERTIES LABELS tools TIMEOUT 300)
endif()

# The integer-overflow build's tools (package 1272a, docs/tools/overflow_checks.md):
# overflow_reports (tools/overflow_reports.py) reads a run's logs against
# tools/overflow_known.txt: a place known by its line and its column inside an
# entry's text, an entry's text on exactly the lines it says (k/n), a program's
# log refused without its end line, a report anywhere on its line, the
# sanitizer's own log files, and the tree's own list checked against the tree;
# overflow_ignorelist_check (tools/overflow_ignorelist_check.py) shows in an
# overflow build's objects that tools/overflow_ignorelist.txt takes effect and
# no more: its test reads no build, and overflow_ignorelist_form runs the tool
# on the tree's list in its --list-only form, the part that needs no overflow
# build. Run alone: ctest -R overflow_
if(Python3_Interpreter_FOUND)
    add_test(NAME overflow_reports_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/overflow_reports_test.py)
    set_tests_properties(overflow_reports_test PROPERTIES LABELS tools TIMEOUT 300)
    add_test(NAME overflow_ignorelist_check_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/overflow_ignorelist_check_test.py)
    set_tests_properties(overflow_ignorelist_check_test PROPERTIES LABELS tools TIMEOUT 300)
    add_test(NAME overflow_ignorelist_form
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/overflow_ignorelist_check.py --list-only)
    set_tests_properties(overflow_ignorelist_form PROPERTIES LABELS tools TIMEOUT 60)
endif()

# merge_blob_check (tools/merge_blob_check.py, DESIGN 948, 961): the merge
# gate's check of a branch's merges, over scratch git repositories made by the
# test: a merge taking a file both sides changed whole from either side is
# refused, unless its message or the package's DESIGN.md entry names the file
# with a reason (WHOLE: <path>: <reason>); a merge keeping both changes is
# clean; a lost hunk of a merge that is neither parent is an INFO line. Run
# alone: ctest -R merge_blob_check
if(Python3_Interpreter_FOUND)
    add_test(NAME merge_blob_check_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/merge_blob_check_test.py)
    set_tests_properties(merge_blob_check_test PROPERTIES LABELS tools TIMEOUT 300)
endif()

# run_blocks (tools/run_blocks.py, DESIGN 570, 924): the library the programs
# of a page link, a scratch tree's build-docs by default and the directory
# --build names (relative to the current directory) otherwise, each a
# scratch libsgcl.a whose function the program prints, the build command
# taken by SGCL_BUILD_WRAPPER (nothing built); a --build with no
# CMakeCache.txt refused with status 2; a program's CRLF line ends equal to a
# block's plain ones, a lone carriage return not. Skipped without clang++ or ar.
# Run alone: ctest -R run_blocks_test
if(Python3_Interpreter_FOUND)
    add_test(NAME run_blocks_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/run_blocks_test.py)
    set_tests_properties(run_blocks_test PROPERTIES LABELS tools TIMEOUT 300 SKIP_RETURN_CODE 77)
endif()

# coro_stack_spill (tools/coro_stack_spill.py, DESIGN 823): the reproducers
# of the coroutine-frame miscompile (LLVM issue 236815) built with
# Apple's and Homebrew's clang at -O2 and -O3, each run as the oracle of the
# tool's verdict on its object, their helpers out of line as the clean
# controls; the clones of frames.s, of which the tool reports one (three at
# the load); the allow file and the arguments it refuses with status 2.
# Skipped with a message without an llvm-objdump or a clang. Run alone:
# ctest -R coro_stack_spill
if(Python3_Interpreter_FOUND)
    add_test(NAME coro_stack_spill_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/coro_stack_spill_test.py)
    set_tests_properties(coro_stack_spill_test PROPERTIES LABELS tools TIMEOUT 600 SKIP_RETURN_CODE 77)
endif()

# lint_rules_grep (tools/lint_rules_grep.py, DESIGN 900, 1001, 1043, 1091): the twenty-one
# text-pattern codes of RULES sections 3-6 (S6, S7, E6, E10, E11, E12, B3, I4, I6,
# I7, I8, I9, I10, N2, X2, S8, E13, R2, P3, O1, H2; E13 and R2 join a header of sgcl/ with
# a source of src/; H2, P3 and O1 information codes, DESIGN 1050). lint_rules_grep_test holds the tool to a scratch tree
# with a positive and a negative form of every code, the marks, the baseline
# (written, held over inserted lines, a new finding, a fixed one), the partial
# runs and the calls it refuses; lint_rules_grep runs it over sgcl/, src/,
# tests/, benchmarks/ and docs/ of this tree against
# tools/lint_rules_grep_baseline.txt (about 2 s).
# Run alone: ctest -R lint_rules_grep
if(Python3_Interpreter_FOUND)
    add_test(NAME lint_rules_grep_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/lint_rules_grep_test.py)
    set_tests_properties(lint_rules_grep_test PROPERTIES LABELS tools TIMEOUT 300)
    add_test(NAME lint_rules_grep
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/lint_rules_grep.py --root ${PROJECT_SOURCE_DIR})
    set_tests_properties(lint_rules_grep PROPERTIES LABELS tools TIMEOUT 300)
endif()

# lint_public_text (tools/lint_public_text.py, DESIGN 862, 1165, 1182): no private path (Y1: a home directory with an
# account's name, a directory of the agents' harness) and no reference to an outside issue (Y2) in the tracked files
# that go public, binary files read as bytes too, both gate codes; Y3, the run's account name as a word of its own,
# never marked or frozen: an information code here (the ctest passes no --account, so nobody's run is refused for
# his account's name), a gate code under --account NAME (DESIGN 1225); --message checks a commit's description.
# lint_public_text_test holds the tool to a scratch git work tree with every spelling both ways, a binary file, the
# marks, the baseline, a new finding of each code failing a plain run, the message and the calls it refuses;
# lint_public_text runs it over this tree's tracked files against
# tools/lint_public_text_baseline.txt and fails on a finding neither marked nor frozen there (about 2-4 s). Both
# skip (77) where there is no git work tree. Run alone: ctest -R lint_public_text
if(Python3_Interpreter_FOUND)
    add_test(NAME lint_public_text_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/lint_public_text_test.py)
    set_tests_properties(lint_public_text_test PROPERTIES LABELS tools TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME lint_public_text
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/lint_public_text.py --root ${PROJECT_SOURCE_DIR})
    set_tests_properties(lint_public_text PROPERTIES LABELS tools TIMEOUT 300 SKIP_RETURN_CODE 77)
endif()

# fuzz_seed_test (tools/fuzz_seed_paths.py, tools/fuzz_seed_owners.py, DESIGN 1182, 1193): the scripts that rewrite
# a home path and a tar owner's account name out of fuzz seeds, on scratch seeds: the rewrite, what stays, a second
# run a no-op, a file they cannot clean left as it was, a wrapper not reproduced refused, a file without
# write permission, a damaged header and a failing llvm-objcopy refused with nothing replaced. Skips (77) without the
# zstd and lz4 tools. Run alone: ctest -R fuzz_seed_test
if(Python3_Interpreter_FOUND)
    add_test(NAME fuzz_seed_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/fuzz_seed_test.py)
    set_tests_properties(fuzz_seed_test PROPERTIES LABELS tools TIMEOUT 300 SKIP_RETURN_CODE 77)
endif()

# fuzz_names_test (tests/fuzz/run.sh, DESIGN 1616): the rule of one name a harness, in scratch trees with the
# runner copied in and stand-ins for ninja, cmake, clang++ and the program (no compiler is started): two
# harnesses of one name in two modules, tests/fuzz/<name>.cpp beside a <name>_fuzz.cpp, and Graph beside graph,
# refused each in every form of a run, naming both, before a directory, a lock or a build; a name of other
# characters than [a-z0-9_] (Graph, x.overflow, x[y]) and an absolute or missing path refused as such; renamed,
# both run; over the names of this tree's tests/, every harness and program goes past the check. Run alone:
# ctest -R fuzz_names_test
if(Python3_Interpreter_FOUND)
    add_test(NAME fuzz_names_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/fuzz_names_test.py)
    # 7.4 s and 41 s of CPU time on 2026-12-02 (the real tree's case: 344 runs of the runner, eight at once);
    # the timeout is a net for load, not a measure
    set_tests_properties(fuzz_names_test PROPERTIES LABELS tools TIMEOUT 300)
endif()

# lint_std_hash (tools/lint_std_hash.py, DESIGN 540, 1043): its errors (a
# std::unordered_* or a std::hash over keys of the input) and its information
# (sgcl's hash containers keyed by an integer with std::hash in the modules
# of src/ that read input), each with a positive and a negative form, the
# marks and the exit status, in a scratch tree. Run alone: ctest -R lint_std_hash
if(Python3_Interpreter_FOUND)
    add_test(NAME lint_std_hash_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/lint_std_hash_test.py)
    set_tests_properties(lint_std_hash_test PROPERTIES LABELS tools TIMEOUT 300)
endif()

# lint_sim (tools/lint_sim.py, DESIGN 609, 1461): every alternative of its
# pattern (the clocks, the entropy, the process id, the host name) reported
# where it is read unrouted and passed in the #else of an `#if
# SGCL_SIMULATION`; what is no read, the engine's directories, a file of the
# allow-list, and an entry with a pattern that allows the host name alone; a
# tree of routed reads, and this tree, at 0 findings. The run over the tree
# is the ctest lint_sim (tests/headers). Run alone: ctest -R lint_sim_test
if(Python3_Interpreter_FOUND)
    add_test(NAME lint_sim_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/lint_sim_test.py)
    set_tests_properties(lint_sim_test PROPERTIES LABELS tools TIMEOUT 300)
endif()

# include_spelling (tools/include_spelling.py, DESIGN 1024): every header of
# the repository included by its path from the root in angle brackets.
# include_spelling_test holds the tool to a scratch tree of every form an
# include line takes (relative, quoted from the root, beside the file, in a
# comment, a string or a macro, a third-party header, a name of two files, a
# fixture tree's own, a page's program, names block and remark, prose, CRLF and
# a byte order mark), its check, its write line for line, the files named, the
# assertion that refuses a write changing anything but include lines, and the
# calls it refuses; include_spelling checks this tree (sgcl/, src/, tests/,
# benchmarks/, tools/, lldb/, the pages of docs/ but STYLE.md and docs/tools/,
# README.md; about 5 s). Run alone: ctest -R include_spelling
if(Python3_Interpreter_FOUND)
    add_test(NAME include_spelling_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/include_spelling_test.py)
    set_tests_properties(include_spelling_test PROPERTIES LABELS tools TIMEOUT 300)
    add_test(NAME include_spelling
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/include_spelling.py --root ${PROJECT_SOURCE_DIR})
    set_tests_properties(include_spelling PROPERTIES LABELS tools TIMEOUT 300)
endif()

# include_cleaner (tools/include_cleaner.py, DESIGN 1097): a scratch tree of
# an include nothing uses, a name reached only through another header, an
# unused and a missing standard header, a platform header left alone, the
# keep and export pragmas, an include used only under #ifndef NDEBUG and a
# unit of src/: --check's findings exactly, --fix's files byte for byte, a
# second check clean, the baseline, a header that does not compile alone,
# the calls it refuses. Skipped without clang-include-cleaner. Run alone:
# ctest -R include_cleaner_test
if(Python3_Interpreter_FOUND)
    add_test(NAME include_cleaner_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/include_cleaner_test.py)
    set_tests_properties(include_cleaner_test PROPERTIES LABELS tools TIMEOUT 300 SKIP_RETURN_CODE 77)
endif()

# unit_memo (tools/unit_memo.py, DESIGN 1341): the key of a scratch unit after
# each change of what it can read (an included file, a branch of #if the
# compiler skips, a name appearing in an earlier -I, a __has_include name, a
# -D, the tool, the SDK, an -isystem header outside the toolchain and one
# inside it), computed includes followed through -D or never memoized, the
# store (a cut entry a miss, prune, drop) and the directories it refuses.
# Needs no compiler. Run alone: ctest -R unit_memo_test
if(Python3_Interpreter_FOUND)
    add_test(NAME unit_memo_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/unit_memo_test.py)
    set_tests_properties(unit_memo_test PROPERTIES LABELS tools TIMEOUT 120)
endif()

# generators_check (tools/generators_check.py, DESIGN 917): every
# deterministic generator of tools/ run again in a scratch copy of the tree,
# its output compared with the committed files byte for byte; the generators
# that download or draw from a source they cannot seed, the tools that are no
# generators, the differences known and the orphans listed in the script with
# their reasons; every source of tools/ and every file that names its
# generator held to those lists. An entry whose oracle (Go, ICU, a Python
# venv, a data set under ~/Programming/oracles) is missing is skipped with a
# line. The generators that run the library's side of a comparison link this
# build's library, with this build's compiler and flags and the sanitizer its
# cache names (SGCL_SANITIZER, DESIGN 940). A few minutes on
# eight processes. generators_check_test holds the tool to a scratch tree of
# two generators: a drift, an unlisted tool, a generated file no entry writes,
# a write the entry does not name, a failing run, an output not written, the
# known differences, a deleted generator, a file naming a generator no entry
# has, the sanitizer of the library's build on the command line, the calls it
# refuses. On macOS only: the tool runs its commands under
# /bin/sh and links .ucd/ by a symbolic link, and the committed math vectors
# are the platform's libm's and Accelerate's (their entries skip elsewhere);
# untested off macOS. Run alone: ctest -R generators_check
if(Python3_Interpreter_FOUND AND APPLE)
    add_test(NAME generators_check_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/generators_check_test.py)
    set_tests_properties(generators_check_test PROPERTIES LABELS tools TIMEOUT 600)
    add_test(NAME generators_check
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/generators_check.py --root ${PROJECT_SOURCE_DIR}
            --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}" --lib $<TARGET_FILE:sgcl>)
    set_tests_properties(generators_check PROPERTIES LABELS tools TIMEOUT 1800)
endif()

# The tools of a class's proof (DESIGN 1297, 1298), each held to a scratch tree
# of its own, and the proof of inplace_vector checked by them:
# proof_tie (tools/proof_tie.py): a public member without its contract, a body
# (a private member's too), a contract, a page or a detail declaration the class
# uses changed under an unchanged record; proof_sizes
# (tools/proof_sizes.py): the arithmetic of sizes of the header as z3 queries,
# for every capacity and size, skipped with a plain message where z3 is not on
# the machine; proof_check (tools/proof_check.py): the proof file's form, its
# labels, its body stamps and its map to the other parts; proof_mutants
# (tools/proof_mutants.py): its test alone, a header of its own mutated, built
# and run through a build.ninja of its own (the run over inplace_vector's
# header, 547 mutants, took 37 minutes with 10 jobs and 4.2 hours of CPU: no
# ctest, it belongs to the stage close, DESIGN 1298). Each takes a few seconds
# (2 to 8 s under a load of 30 to 40 on 24 cores). The compiler and flags are the
# build's (SGCL_TOOL_CXX_FLAGS). Run alone: ctest -R proof_
if(Python3_Interpreter_FOUND AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    foreach(t tie sizes check)
        add_test(NAME proof_${t}_test
            COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/proof_${t}_test.py
                --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
        set_tests_properties(proof_${t}_test PROPERTIES LABELS tools TIMEOUT 300 SKIP_RETURN_CODE 77)
    endforeach()
    add_test(NAME proof_mutants_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/proof_mutants_test.py --cxx ${CMAKE_CXX_COMPILER})
    set_tests_properties(proof_mutants_test PROPERTIES LABELS tools TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME inplace_vector_proof_tie
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/proof_tie.py
            ${PROJECT_SOURCE_DIR}/tests/containers/proof/inplace_vector.tie --root ${PROJECT_SOURCE_DIR}
            --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
    add_test(NAME inplace_vector_proof_sizes
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/proof_sizes.py
            ${PROJECT_SOURCE_DIR}/tests/containers/proof/inplace_vector.sizes --root ${PROJECT_SOURCE_DIR}
            --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
    add_test(NAME inplace_vector_proof_check
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/proof_check.py
            ${PROJECT_SOURCE_DIR}/tests/containers/proof/inplace_vector.proof --root ${PROJECT_SOURCE_DIR}
            --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
    set_tests_properties(inplace_vector_proof_tie inplace_vector_proof_sizes inplace_vector_proof_check
        PROPERTIES LABELS tools TIMEOUT 900 SKIP_RETURN_CODE 77)
endif()

# proof_sizes_exec (tools/proof_sizes_exec.py, DESIGN 1384): the verdicts of
# proof_sizes checked by execution. Generated classes over the forms of the
# tool's lists its page names, in a variant true by construction and one false
# with its falsifying values, each run over small capacities and sizes in a
# build whose checks stop at the failure each kind of site means; a "holds", or
# a site the tool lists nowhere, where a run stops is a wrong proof (status 1),
# a planted failure no run stops a defect of the harness (status 2). The seeds
# are fixed; every compile, driver and tool run under a time and a memory cap,
# one tool (one solver) at a time; skipped with a plain line without clang, z3
# or the sanitizers' runtime. proof_sizes_exec_test: the script's own (the same
# seed gives the same files byte for byte, the generator's labels, the
# comparison's rules, the skip, the old tools' wrong proofs found). Run alone:
# ctest -R proof_sizes_exec
if(Python3_Interpreter_FOUND AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_test(NAME proof_sizes_exec
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/proof_sizes_exec.py --seeds 1,2,3 --quiet
            --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
    add_test(NAME proof_sizes_exec_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/proof_sizes_exec_test.py
            --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
    set_tests_properties(proof_sizes_exec proof_sizes_exec_test
        PROPERTIES LABELS tools TIMEOUT 600 SKIP_RETURN_CODE 77)
endif()

# The proof of math::money (DESIGN 1337), a class defined in its source file:
# the tie, the sizes and the proof file over sgcl/math/money.h and
# src/math/money.cpp, as inplace_vector's above. Run alone: ctest -R money_proof_
if(Python3_Interpreter_FOUND AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    foreach(t tie sizes)
        add_test(NAME money_proof_${t}
            COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/proof_${t}.py
                ${PROJECT_SOURCE_DIR}/tests/math/proof/money.${t} --root ${PROJECT_SOURCE_DIR}
                --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
    endforeach()
    add_test(NAME money_proof_check
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/proof_check.py
            ${PROJECT_SOURCE_DIR}/tests/math/proof/money.proof --root ${PROJECT_SOURCE_DIR}
            --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
    set_tests_properties(money_proof_tie money_proof_sizes money_proof_check
        PROPERTIES LABELS tools TIMEOUT 900 SKIP_RETURN_CODE 77)
endif()

# The proof of math::decimal (DESIGN 1574), a class defined in its source file
# as money's: the tie, the sizes and the proof file over sgcl/math/decimal.h
# and src/math/decimal.cpp. Run alone: ctest -R decimal_proof_
if(Python3_Interpreter_FOUND AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    foreach(t tie sizes)
        add_test(NAME decimal_proof_${t}
            COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/proof_${t}.py
                ${PROJECT_SOURCE_DIR}/tests/math/proof/decimal.${t} --root ${PROJECT_SOURCE_DIR}
                --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
    endforeach()
    add_test(NAME decimal_proof_check
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/proof_check.py
            ${PROJECT_SOURCE_DIR}/tests/math/proof/decimal.proof --root ${PROJECT_SOURCE_DIR}
            --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
    set_tests_properties(decimal_proof_tie decimal_proof_sizes decimal_proof_check
        PROPERTIES LABELS tools TIMEOUT 900 SKIP_RETURN_CODE 77)
endif()

# The steps of money's proof checked by Lean (DESIGN 1545, 1546): the Lean
# project tests/proof_lean/ built by tools/proof_lean.py in this build
# directory (in a new run.* directory of proof_lean/ for each run, removed at
# its end, never in the source tree), with the toolchain its lean-toolchain
# pins, run from where elan installed it (nothing fetched) and held to the
# digest of its files that tests/proof_lean/lean-toolchain.sha256 records,
# taken before the build and again after the reader; no lake: each module
# compiled by the toolchain's lean, and every step over the project's code
# (each compile, the replay, the reader, the oracle's program) confined by
# macOS's sandbox-exec to a directory of its own, no process started, the
# confinement probed at every build (round 4); refused, never passed, on a
# machine where it cannot be set up. Under tools/run_capped.py's caps (8192
# MiB for the process group, 240 s a step, 256 MiB a file, 1 GiB and 10000
# entries a step's directory); one Lean build at a time (a flock on
# proof_lean/lock, and the ctest lock below). Skipped (77) with a plain line
# where Lean or the pinned toolchain is absent; a project outside the closed
# form of proof_lean.md is refused before any compile: first by the tool's
# own reading of the text, then by the toolchain's own parser over every
# file, confined, every kind of its syntax held to the tool's list (round 6:
# so that no code of the project runs in a compile and the declarations
# checked are the ones Lean elaborates from the models' text).
# money_proof_lean: the library built, its modules replayed by the
# toolchain's leanchecker (the toolchain's lib first in its search path), the
# axioms, binders and statement of every public theorem and definition read
# by the tool's reader (a program that imports Lean alone, elaborates no
# command of the project, runs none of its code, replays each module file of
# the library in the kernel itself and reads every fact from the declarations
# the kernel accepted, never from a file's lookup table) into
# proof_lean/axioms.log, then proof_check over money.proof
# with that log (the `checked lean` steps). money_proof_lean_oracle: the same
# build, replay and reading in proof_lean_oracle/, then the models as a
# program (compiled to C by the toolchain's lean, built by its leanc, in a
# directory of its own after them; the entry after money_proof_lean when
# both run) and the C++ members, tests/proof_lean/oracle/money.cpp, which the
# tool compiles with the build's compiler, flags and the library's interface
# definitions and links with the built library (round 8: no target of its
# own, so the entry runs where only the library and the test programs were
# built), both given the lines of tests/proof_lean/oracle/money_inputs.py;
# the two outputs compared whole.
# proof_lean_cases: small projects of its own built with the pinned toolchain
# (the review's caseC and caseD, a project that tries the reader, a second
# library target, a `variable [C]`, the review's h2 and h3 of round 2, two
# notations over instances of the project's own, the review's h4 of round 3,
# writes outside by other routes, a full disk and a fork without end, a
# lakefile.lean, a text read two ways, the review's R4-1 of round 4, each
# part of a module file changed after its compile, a module file changed
# after the replay, the review's R5-1 of round 5, every form by which a text
# could read one way to the tool and another to Lean and every kind that runs
# code or changes a later reading, and every way the scopes change what an
# `open` means (round 7), each refused by the parser's reading) in
# proof_lean_cases/ of this build
# directory, each refused or found. proof_lean_test and run_capped_test: the
# two tools' own tests (no Lean).
# Measured through the build seat at a load of about 6 (2026-11-22, round 6,
# request 17649): money_proof_lean 39 s (the toolchain's digest, the probe,
# the parser's reading, the library built from nothing, the replay, the
# reader, the digest again, then proof_check), money_proof_lean_oracle 38 s
# (the same, then the oracle program and both sides), proof_lean_cases 256 s,
# proof_lean_test 18 s, run_capped_test 8 s. Round 8 (request 50213, load 15,
# the library alone built): money_proof_lean_oracle 37 s, the C++ side's
# compile in it 1.4 s and 350 MB. Each TIMEOUT is a
# net, not a bound: about 15 to 40 times the run
# (proof_lean_cases 1800 s, about 7 times its 256 s), for a loaded machine; the watchdog's 240 s a step stops a runaway Lean before it. By
# default a TIMEOUT ends the test's whole process tree with a signal no handler
# sees, the Lean process group included (ctest follows the tree by parent; a
# session of its own does not take a process out of it), and run_capped then
# writes no line of its own; TIMEOUT_SIGNAL_NAME SIGTERM has ctest send the
# tool a SIGTERM first, on which run_capped kills the group itself and writes
# its line (measured with cmake 4.1.2, 2026-11-22).
# Run alone: ctest -R proof_lean
if(Python3_Interpreter_FOUND)
    add_test(NAME run_capped_test COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/run_capped_test.py)
    add_test(NAME proof_lean_test COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/proof_lean_test.py)
    set_tests_properties(run_capped_test proof_lean_test PROPERTIES LABELS tools TIMEOUT 300)
    add_test(NAME proof_lean_cases
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/proof_lean_cases.py
            --work ${PROJECT_BINARY_DIR}/proof_lean_cases --seconds 240)
    set_tests_properties(proof_lean_cases PROPERTIES LABELS tools TIMEOUT 1800 SKIP_RETURN_CODE 77
        RESOURCE_LOCK proof_lean TIMEOUT_SIGNAL_NAME SIGTERM)
endif()
if(Python3_Interpreter_FOUND AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_test(NAME money_proof_lean
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/proof_lean.py check
            --project ${PROJECT_SOURCE_DIR}/tests/proof_lean --work ${PROJECT_BINARY_DIR}/proof_lean --seconds 240
            --proof ${PROJECT_SOURCE_DIR}/tests/math/proof/money.proof --root ${PROJECT_SOURCE_DIR}
            --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
    set_tests_properties(money_proof_lean PROPERTIES LABELS tools TIMEOUT 600 SKIP_RETURN_CODE 77
        RESOURCE_LOCK proof_lean TIMEOUT_SIGNAL_NAME SIGTERM)
    # decimal_proof_lean (DESIGN 1574): the same build, replay and reading in proof_lean_decimal/, then proof_check
    # over decimal.proof with that log (its rounding and digit steps, tests/proof_lean/Sgcl/Decimal/); 67 s through
    # the build seat (request 76853, 2026-11-23), its TIMEOUT of 600 s about 9 times that, the lock, caps and skip
    # status money's
    add_test(NAME decimal_proof_lean
        COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/proof_lean.py check
            --project ${PROJECT_SOURCE_DIR}/tests/proof_lean --work ${PROJECT_BINARY_DIR}/proof_lean_decimal --seconds 240
            --proof ${PROJECT_SOURCE_DIR}/tests/math/proof/decimal.proof --root ${PROJECT_SOURCE_DIR}
            --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${SGCL_TOOL_CXX_FLAGS}")
    set_tests_properties(decimal_proof_lean PROPERTIES LABELS tools TIMEOUT 600 SKIP_RETURN_CODE 77
        RESOURCE_LOCK proof_lean TIMEOUT_SIGNAL_NAME SIGTERM)
    if(TARGET sgcl)
        # the C++ side is compiled by the tool against the built library (round 8): no target of its own, so the
        # entry runs where only the library and the test programs were built; the sanitizer of the build goes to
        # the program as it goes to every unit of the build
        set(MONEY_ORACLE_CXX_FLAGS "${SGCL_TOOL_CXX_FLAGS}")
        if(SGCL_SANITIZER AND NOT MSVC)
            string(APPEND MONEY_ORACLE_CXX_FLAGS " -fsanitize=${SGCL_SANITIZER}")
        endif()
        add_test(NAME money_proof_lean_oracle
            COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/proof_lean.py oracle
                --project ${PROJECT_SOURCE_DIR}/tests/proof_lean --work ${PROJECT_BINARY_DIR}/proof_lean_oracle
                --seconds 240 --root ${PROJECT_SOURCE_DIR}
                --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${MONEY_ORACLE_CXX_FLAGS}"
                "--cxx-defs=$<JOIN:$<TARGET_PROPERTY:sgcl,INTERFACE_COMPILE_DEFINITIONS>, >" --lib $<TARGET_FILE:sgcl>
                --inputs ${PROJECT_SOURCE_DIR}/tests/proof_lean/oracle/money_inputs.py)
        set_tests_properties(money_proof_lean_oracle PROPERTIES LABELS tools TIMEOUT 600 SKIP_RETURN_CODE 77
            RESOURCE_LOCK proof_lean TIMEOUT_SIGNAL_NAME SIGTERM DEPENDS money_proof_lean)
        # decimal_proof_lean_oracle (DESIGN 1574): the same, its C++ side tests/proof_lean/oracle/decimal.cpp
        # (--side) over the lines of decimal_inputs.py, which the same Lean program answers by decimal's models;
        # 43 s through the build seat (request 76853), its TIMEOUT of 600 s about 14 times that
        add_test(NAME decimal_proof_lean_oracle
            COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/proof_lean.py oracle
                --project ${PROJECT_SOURCE_DIR}/tests/proof_lean --work ${PROJECT_BINARY_DIR}/proof_lean_decimal_oracle
                --seconds 240 --root ${PROJECT_SOURCE_DIR}
                --cxx ${CMAKE_CXX_COMPILER} "--cxx-flags=${MONEY_ORACLE_CXX_FLAGS}"
                "--cxx-defs=$<JOIN:$<TARGET_PROPERTY:sgcl,INTERFACE_COMPILE_DEFINITIONS>, >" --lib $<TARGET_FILE:sgcl>
                --inputs ${PROJECT_SOURCE_DIR}/tests/proof_lean/oracle/decimal_inputs.py --side oracle/decimal.cpp)
        set_tests_properties(decimal_proof_lean_oracle PROPERTIES LABELS tools TIMEOUT 600 SKIP_RETURN_CODE 77
            RESOURCE_LOCK proof_lean TIMEOUT_SIGNAL_NAME SIGTERM DEPENDS decimal_proof_lean)
    endif()
endif()

# build_seat (tools/build_seat.py, tools/build_request.py, DESIGN 1303, 1308,
# 1311, 1316, 1322, 1343, 1373): the seat's runner and client over a tiny
# CMake project of the test's own in its temporary directory (a git repository
# whose conservative-stack is the tip, a branch per package checked out in a
# worktree of its own), 95 cases: the queue, a request's set taken from its
# worktree as it stood (committed or not, untracked, removed, odd names), the
# base built in place and a directory per package and configuration cloned
# from it (what a run left put back; two packages compiling nothing of each
# other; the tip moving under a package; a remake), the other compositions in
# directories of their own (side A in a tip directory with its programs kept,
# the old code in an old directory, a compile time in the aside directory, a
# reviewer's probe in one made for it), a file both sides changed refused by
# name, --verify and --checks, the drop, --withdraw, --measure-file, a runner
# killed while it lays, makes, keeps or removes, the hand-over (a program with
# its helpers, its tree and its debug information), malformed and former-form
# requests refused with the runner going on, the hold, the tip's lint plugin,
# the three checks, the author's four checks that start a compiler (the real
# tools over a tiny sgcl/; DESIGN 1468), the compile time, ctest entries, a
# stop and a restart. Nothing of this tree is built; 397 s measured at load 19
# to 24 and 673 s beside an integration batch's build at load about 38
# (2026-11-13, 91 cases); 429 s and 465 s at load 10 to 17 (2026-11-18, 95).
# The TIMEOUT is a net, not a bound: the longest run measured, 673 s, four
# times over (2700 s), for a loaded machine.
# Skipped without cmake or ninja. Run alone: ctest -R build_seat
if(Python3_Interpreter_FOUND)
    add_test(NAME build_seat_test
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/build_seat_test.py)
    set_tests_properties(build_seat_test PROPERTIES LABELS tools TIMEOUT 2700 SKIP_RETURN_CODE 77)
endif()

# -Werror=return-type (CMakeLists.txt, package 1437): a function that falls
# off its end without a value stops the build. return_type/falls_off.cpp holds
# two, a function returning a class (a task, as package 1433's first cut of a
# fix: no co_ statement, so a plain function returning nothing) and an int
# function whose last branch returns nothing; the ctest return_type_falls_off
# builds its object, outside `all`, in this build directory and passes when
# the build stops with the error. return_type_control builds the same source
# with every function returning (RETURN_TYPE_CONTROL) and passes when it
# builds, so that the first fails for the flag alone. clang and GCC alone, as
# the flag. Run alone: ctest -R return_type
if(NOT MSVC)
    add_library(return_type_falls_off OBJECT EXCLUDE_FROM_ALL return_type/falls_off.cpp)
    add_library(return_type_control OBJECT EXCLUDE_FROM_ALL return_type/falls_off.cpp)
    target_compile_definitions(return_type_control PRIVATE RETURN_TYPE_CONTROL)
    add_test(NAME return_type_falls_off
        COMMAND ${CMAKE_COMMAND} --build . --target return_type_falls_off
        WORKING_DIRECTORY ${PROJECT_BINARY_DIR})
    # clang prints [-Werror,-Wreturn-type], GCC [-Werror=return-type]: either passes
    # (GCC's form untested on this machine, which builds with clang alone)
    set_tests_properties(return_type_falls_off PROPERTIES LABELS tools TIMEOUT 300
        PASS_REGULAR_EXPRESSION "Werror,-Wreturn-type;Werror=return-type")
    add_test(NAME return_type_control
        COMMAND ${CMAKE_COMMAND} --build . --target return_type_control
        WORKING_DIRECTORY ${PROJECT_BINARY_DIR})
    set_tests_properties(return_type_control PROPERTIES LABELS tools TIMEOUT 300)
endif()
