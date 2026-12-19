# The tie of a class's proof

`tools/proof_tie.py` ties a class's members to their contracts and their pages (DESIGN 1297, 1298, 1337). The proof
of a class keeps its contracts as C++ expressions in a header of the tests (for `inplace_vector`,
`tests/containers/inplace_vector_contracts.h`; for `math::money`, `tests/math/money_contracts.h`), and a record
(`tests/containers/proof/inplace_vector.tie`, `tests/math/proof/money.tie`) holds, for every public member and every
free function of the class's header that takes the class (as its first parameter or a later one), a stamp of the member's body, of its contract and of each
of its pages. A member declared in the class and defined apart from it, inline after the class or in a source file
the record names (`source src/math/money.cpp`), is stamped as its declaration with each definition, in the order of
the files: a definition is matched to its declaration by the compiler, not by its name. The record holds as well a
stamp of what the proof rests on beside them: every private and protected member's body, the class's text outside
its functions (its members' types, its bases, its constants), every declaration of a `detail` namespace of the tree
that the class, its free functions or the definitions apart from it name as `detail::<name>` (a namespace below
`detail` written out, `detail::cldr::CurrencyAccess`), with those that a declaration of the class's header, of its
source files or of a private header under `src/` names in turn, and every declaration a source file keeps to itself
(its unnamed namespace, its static functions and constants) that the definitions name, with those it names in turn;
the rest of each source file (its other functions of any linkage, its includes, its constants) is stamped with the
class's text outside its functions. The tool reads the class's header, its source files and the contracts' header through clang's syntax tree and fails
when a member has no contract, when a member is declared and defined nowhere the record reads, or when anything
stamped changed while its row in the record did not: a change of the class, of its source or of the declarations
they name cannot pass without its proof being read again.

A stamp is the first 12 hex digits of SHA-256 of the text with its comments taken out and its white space collapsed,
so a comment or a line break changes no stamp; a page's stamp is that of its whole text, white space collapsed. The
contracts' header has one stamp more, `shared`, of its text outside the contracts (the invariant, the observers): a
change there is a change of every contract. A `detail` declaration's stamp is that of the text of every declaration
of its name (a template with its specializations), each with the path of its file; one of a namespace below `detail`
has its row under that path (`uses cldr::CurrencyAccess`). The text is cut by the compiler's offsets, which count
bytes, so a character outside ASCII above a declaration moves no stamp.

## What it checks

| Code | Finding |
|---|---|
| `T1` | A public member or free function of the header without a contract |
| `T2` | A contract that names no member of the header and no provider row |
| `T3` | A contract whose body checks nothing (holds none of the record's `checks` tokens); the deleted contract of a deleted member (`money(std::nullptr_t) = delete`) is its member's contract, the form compiling for neither |
| `T4` | A member, private ones included, without a row in the record, or a row naming no member |
| `T5` | A member's body changed since its row was written, a private one's included, or the class's text outside its functions, or a source file's text outside what the rows and the `uses` rows stamp |
| `T6` | A contract changed since its row was written, or the `shared` text of the contracts' header |
| `T7` | A page changed since its row was written, or a page that is not there |
| `T8` | A `detail` or source-internal declaration the class uses changed since its row was written, one without a row, or a row naming none it uses |
| `T9` | A member or free function declared without its body and defined in none of the record's files (the header, its `source` files): its definition would lie outside the proof |

The record names the header, the class, its source files (`source`), the contract class, the pages' directory and the page of
a member whose page is not named after it (`page-of`), the contract class's members that are no contract (`helper`),
a member the class takes from a provider, whose body lies outside this proof (`provider`), the stamp of the class's
text outside its functions with each source file's text outside the stamped definitions and declarations (`rest`),
a row per private or protected member (`private <key> | body <stamp>`) and a
row per `detail` declaration used (`uses <name> | text <stamp>`). Its form is at the top of the tool's source.

## Running it

```sh
python3 -I tools/proof_tie.py tests/containers/proof/inplace_vector.tie
python3 -I tools/proof_tie.py tests/containers/proof/inplace_vector.tie --write
python3 -I tools/proof_tie.py tests/math/proof/money.tie
```

`--root DIR` reads another tree; `--cxx` and `--cxx-flags` name the compiler and its flags (the ctest passes the
build's). Exit 0: no finding; 1: findings, a line each; 2: a call it cannot answer (the compiler refused the header,
a file missing, a new member without a page). The ctest `inplace_vector_proof_tie` runs it over the tree in about
8 s (79 members and free functions, 76 contracts, 2 of them of a provider's operators, 15 private members, 14
`detail` declarations); `money_proof_tie` in about 50 s under a load of 38 on 24 cores, 34 s of CPU (30 members
and free functions, 18 of them defined in the source, 1 private member, 9 `detail` and source-internal
declarations): each filter the tool asks the compiler for parses the unit again, about 1.5 s for money's source,
and the record asks for twenty.

## A finding

A finding is answered by reading, never by a mark: the changed member against its contract and its page, the
contract made to say what the body and the page now say, and then `--write`, which renews every stamp, keeps each
row's pages and gives a new member the page `page-of` or its name names. `--write` after a change nobody read
passes the tool and is a fault of the change; the review reads the contracts the diff changed against the pages.

## What it does not cover

- Whether a contract says what the page promises: a contract weaker than its page passes. That stays the author's
  and the reviewer's reading.
- What a body does: a stamp tells that it changed, not whether the contract still holds of it; the domain program
  and the size obligations decide that.
- A member reached only through a macro or a type the compiler's tree does not show as the class's member.
- A `detail` declaration of another header is stamped by its own text and not followed further: what it uses in
  turn (the bytes a `fill_bytes` reaches, the engine's traits behind `MayContainTracked`, the currency tables behind
  `cldr::CurrencyAccess`) is a premise of the proof file, named there, not stamped here. A source file other than
  the record's (another class's `.cpp` whose function the class calls through a public header) is not read: its
  function is a public one, its own proof's.
- What the class uses outside a `detail` namespace and its source files (the standard library, the core's aliases,
  other modules' public types, the providers whose bodies the `provider` rows leave out, a declaration of a private
  header under `src/` outside a `detail` namespace) and a `detail` name the class reaches without writing `detail::`
  (a using-declaration): the class's own code writes every such name qualified today.
- A name a followed declaration writes unqualified is matched to the declarations of that name in its namespace and
  the namespaces around it, not by the compiler's lookup: a parameter that shares a declaration's name adds a row
  that changes nothing; a declaration reached only through a name the text does not spell (an argument-dependent
  call of an operator) is not followed.
- The kinds of class the tool has been held to: a class template whose members are all in its header
  (`inplace_vector`) and a value class whose members are defined in its source (`money`). A handle whose state is
  defined in `src/` (`struct State;`): the state's definition and its member functions are neither the class's
  members nor `detail` nor source-internal declarations, so no row stamps them one by one; they are stamped only as
  part of the source file's rest, which changes as a whole. A coroutine member's frame and what another thread
  writes are no text the tie can stamp more of than its body.
- A member defined per platform under `#if` (a definition for Linux and one for Windows): the tool reads the units
  as the compiler on this machine sees them, so only the definition of the platform it runs on has a row and its
  stamp. Another platform's branch, text the compiler skips, is stamped only as part of the rest, where the rest
  holds it: in a source file, whose text outside the stamped definitions all joins the rest, and inside the class's
  braces in the header. A change of it there is a `T5` of the rest, never of the member's row, so the record is
  renewed with nothing saying which platform's text moved. In the header outside the class (a member defined after
  the class), another platform's branch is stamped nowhere and changes nothing.

## Its test

`tests/tools/proof_tie_test.py`, the ctest `proof_tie_test` (label `tools`), writes a scratch tree with a small class
template, its contracts, its pages and its record, and holds the tool to twenty-four cases, each a change and the
findings it must give exactly: a member added, a body changed, a page sentence changed, a contract removed, a
private helper's body changed, a `detail` trait the class uses changed (and one it does not use, which gives
nothing), a function of a namespace below `detail` and the one it calls, a declaration below characters outside
ASCII, a deleted member with a deleted contract and a deleted contract of a member that is not deleted, among
them. A second scratch tree holds a class whose members are defined in a source file, inline after the class and in
the class, and fifteen cases more: a body, a friend's and a free function's body in the source changed, a comment
of the source changed (nothing), a helper of the unnamed namespace, the helper it calls, a constant, a static
function and an access struct of a private header changed, a definition taken out of the source (`T9`), the record
without its `source` line, a member moved from the header to the source, and a function of the source's named
namespace with external linkage that a member calls changed (`T5` of the rest). A third scratch tree holds a class
whose free functions take it as a later parameter, as `math::decimal`'s `format_value` and `operator<<` do, and four
cases more: nothing changed (a row for each of the two, none for a free function of a listed name none of whose
parameters names the class), each one's contract removed (`T1`), and one's body in the source changed (`T5`). It
takes about 25 s under a load of 38 on 24 cores.

```sh
python3 -I tests/tools/proof_tie_test.py
```

## See also

- [The tools](README.md)
- [The size obligations of a class's proof](proof_sizes.md)
- [The check of a proof file](proof_check.md)
- [The mutants of a class's header](proof_mutants.md)
