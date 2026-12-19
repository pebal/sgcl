# The docs lint

`tools/lint_docs.py` reads the pages of `docs/sgcl` and `docs/tools`, and the pages in prose it is given by name,
and reports what breaks a rule of the form of [STYLE](../STYLE.md), section 1: what a reader of the page would see
broken, and what the headers decide about the page; of section 2, the two rules of the results a program drops,
`(void)` and `close()`, and the spelling of an include. It compiles nothing; the
programs of a page are compiled and run by `tools/run_blocks.py`. Every page a change touches is handed in with 0
findings (STYLE, section 5, item 3).

The tool reads the headers of the tree, its `sgcl/`, once before the pages: the tags of every module's `family.h`
with a template's parameter, the providers of every module's `mixin/` with their parameters, the interface values
(a class with a member `const detail::<X>Table* _table`), the concepts of every `namespace req`, and every class with
its bases and its `families` line. The rules of the families are decided against them, not against a list kept by
hand (DESIGN 793, 796).

## What it checks

| Rule | What it reports |
|---|---|
| `breadcrumb`, `title` | A page that does not open with its breadcrumb (the link of sgcl first); not one `# ` title, a title not qualified with `sgcl::`, an unescaped `<`, a class template's title without its parameters |
| `html`, `link`, `link-text`, `table` | An HTML tag outside code; a relative link to a file or a heading that does not exist, backticks or an unescaped `<` in a link's text; a table without its header row, a column that does not start with a capital letter, a first column named Page |
| `fragment`, `detail`, `overloads` | A block of statements outside a program; a program that names `detail::`; overload numbers out of their column, or the old `/*(n)*/` |
| `include` | In a program or a names block, a header of the tree included in quotes rather than by its path from the root in angle brackets, and a names block's remark naming the module's header so (DESIGN 1024); a quoted name of no file of the tree (a header the program's build makes) is not read |
| `V1` | In a program, `(void)` before a call: a result the program drops is written plainly. The cast stands only before the result of a function the headers declare `[[nodiscard]]`, on a line that ends with the mark `// nodiscard: <why the program drops it>`; the mark on a call the headers do not declare `[[nodiscard]]` is a finding too. A `(void)` before anything but a bare name is a finding, in parentheses or not (`(void)(a + f())`); `(void)x;` of a variable is no call |
| `V2` | In a program, a statement that is a bare `x.close();`, `co_await x.async_close();` or `x.async_close().wait();` where the close of `x` returns a result: the close reports whether the object closed cleanly, for a writer the first error of its writes, so a program that closes checks it (`if (auto done = x.close(); !done) println("{}", done.error().message());`, or `println("{}", x.close().has_value());`) |
| `sections`, `readme` | The sections of a page of a method, a function, a class, an enumeration, a requirement and a README, their order and the required ones; a README with a program or tables out of order, a module's tables Mixins, Families and Requirements out of that order |
| `file-name`, `async-pair`, `enum`, `constant` | A file name with other characters, an operator's page not named as cppreference names it, a page of `async_x` beside `x`, an enumeration without its table, a page of a constant |
| `box` | The line of box missing, repeated, misspelled or out of place on a page of `tools/box_types.txt`, present on another page; a listed page that does not exist |
| `family-files`, `provider-files` | A tag or a provider without its page, a page in `family/` or `mixin/` without its tag or its header |
| `family-title`, `provider-title` | A tag's page not titled by the header (`sgcl::io::family::reader`, `sgcl::family::contiguous\<T\>` with the header's parameter); a provider's page not titled with the header's parameters, their defaults dropped |
| `family-sections`, `contract-table`, `family-provider` | A tag's page without the nine sections of STYLE in their order, or with another; a contract without the columns `Member \| Signature \| Meaning \| Condition \| Complexity` or without a row; `## Provider` without the link to the module's provider of the tag's name (any provider, else `None.`); `## Value` without the link to every interface value whose line lists the family (else `None.`) |
| `family-readme`, `provider-readme` | A README of the families without its four sections, or whose `## Families` rows are not the module's tags; a README of the providers without its four sections, with `## Families`, or whose `## Mixins` rows are not the module's providers |
| `provider-page` | A provider's description without the link to its family; no `## Rules`, `## Template parameters`, `## Example` or `## See also`; `req::declares<` in its programs |
| `req-dir` | A `req/` outside `docs/sgcl/core`, a page in it that is no concept of a `namespace req` |
| `from-group`, `from-missing` | A `#### From` group not spelled as a program names the provider under `using namespace sgcl;` (`mixin::x` for core's, `io::mixin::x` for another module's), naming no provider or one the class does not derive (itself or through a base of `detail` of its module, the module read from the header's path, since core's stand in `sgcl::detail`; a class with a base the headers declare as an alias in a namespace `detail`, itself or through such a base, is not refused, what the alias gives being decided at instantiation), a row that does not link a page in the provider's directory; a class that derives a provider which gives members (a method page in its directory) without its group |
| `families-line` | A class whose header gives it a `using families =` line without one in its names block; a tag of the header's `sgcl::families<…>` missing from the page's line, or a tag on the page's line the header's does not list (a line written through a detail alias: the line's presence alone) |
| `value-page` | An interface value's page without the line of box, its families line, `## Rules` naming `logic_error` and the lvalue that does not bind, or `## How it works` |
| `removed-form` | Anywhere on a page, in prose or a program: a provider as a parameter (`mixin::x<D>&`, `<Derived>&`), `req::declares<` of a provider, `detail::Declares`, `mixin::mixin<`, a `req::<name>` that is no concept of the headers, a provider spelled with no header |
| `private-reference` | Anywhere on a page, in prose, a block or over a line break: a citation its reader cannot open, since the public tree does not hold it: the record of decisions (`DESIGN 12`, `DESIGN.md`), the rule files (`RULES 3.1`, `MIXINS.md`), their directory `.agent/`, a package by its number (`package 1576`). The sentence gives the fact itself |

The pages of `docs/tools` follow their own section of STYLE: of the rules above only `file-name`, `html`, `link`,
`link-text` and `table` hold for them, and `tool-page` in place of the others — no breadcrumb, one title, a `sh`
block with the command, the exit codes, how a finding is accepted or marked, a section of what the tool does not
cover; the README with the table `Tool | What it checks` linking every page.

A page of `docs/` outside `docs/sgcl` and `docs/tools` — the account of the engine in `docs/garbage_collector`,
`docs/README.md`, and the root's `README.md` too — is a page in prose, decided by its path, with no list of pages
(DESIGN 1084): neither a reference page nor a tool's. Of the rules above `file-name`, `html`, `link`, `link-text`,
`table`, `fragment`, `detail`, `include`, `V1`, `V2` and `private-reference` hold for it (its programs follow section 2 of STYLE as every
page's do), and `prose-page` in place of the others — no breadcrumb, one `# ` title, none of the sections of a
reference page (`## Parameters`, `## Return value`, `## Member functions`, …); the sections of a class's page are
never asked of it, so its own sections (`## How it works`, `## Memory`) stand as the page needs them. A page named
`benchmarks.md` there keeps its own kind, a module's page of benchmarks. Before DESIGN 1084 such a page was read as a
class's page (`overview.md` gave 12 findings, `how-it-works.md` 21; both give none now).

## Running it

```sh
python3 -I tools/lint_docs.py                          # every page of docs/sgcl and docs/tools
python3 -I tools/lint_docs.py docs/sgcl/io/family      # the pages under a directory, or pages by name
python3 -I tools/lint_docs.py --changed                # the pages that differ from git HEAD
python3 -I tools/lint_docs.py docs/garbage_collector   # pages in prose, read by every rule only when named
python3 -I tools/lint_docs.py --root TREE docs/sgcl    # the pages and headers of another tree
python3 -I tools/lint_docs.py --update-baseline        # freeze today's V1 and V2 findings (the whole tree)
```

Every finding is a line `<page>:<line>: <rule>: <what>`; a finding about a header (a tag or a provider without a
page) names the header. The last line counts the pages and the findings. The page of a class `demo::file` of the
test's tree, which derives `demo::mixin::reader` and spells its group `#### From mixin::reader`, gives:

```text
docs/sgcl/demo/file/README.md:21: from-group: mixin::reader: no such provider (a module's provider is spelled <module>::mixin::x)
docs/sgcl/demo/file/README.md:3: from-missing: the class derives demo::mixin::reader: its group `#### From demo::mixin::reader`
1 pages, 2 findings
```

A run without an argument and `--changed` read the pages of `docs/sgcl` and `docs/tools`, and for `private-reference`
alone the root's `README.md`, `docs/README.md` and `docs/garbage_collector`, which the count of pages leaves out; every
other rule reads a page in prose when it, or its directory, is named. A whole run, 9548 pages, took about 10 s of CPU time, of which the headers take 3.4 s (2.8 s before `V1` and `V2`
read the declarations of the functions), on an Apple M2 Ultra under a load average of 40 shared with other builds;
a directory takes the headers' time and its own, 4 s for io's 579 pages. On 2026-11-07 a whole run read 9616 pages
in 9.9 s (9.2 s of CPU) under a load average of 7–10, 0 findings.

| Exit status | Meaning |
|---|---|
| 0 | No finding |
| 1 | A finding |
| 2 | A tree without `sgcl/`, or without a tag in any `family.h`: the rules of the families cannot be decided there; `--root` without a directory |

## A finding

No finding is accepted or marked in a page, with one exception: the mark `// nodiscard: <why>` of `V1`, which says
on its line why a program drops a `[[nodiscard]]` result. A page in an old form is moved to the form of STYLE, and a
rule that is wrong is changed in the tool and in STYLE together, with its case in the test. A page whose form the
headers cannot decide — a class the tool does not find in its header (an alias it cannot follow, a specialization) —
is checked by the rules that need no class, and the review checks the rest.

`V1` and `V2` alone have a baseline, `tools/lint_docs_baseline.txt` (DESIGN 981): one row a page and code, the code
and the page's path separated by a tab, for the pages of the packages that are open when the two codes come, which
their docs agents clean. The findings of a listed page and code do not fail the run; the last line counts them
(for example `9548 pages, 0 findings, 12 baselined`). A row whose page has no finding any more is reported as a
note, and the package that cleaned the page drops it. `--update-baseline` rewrites the file from a run over the whole
tree. The file holds no row today (every page is clean), and stays for the next pages written in the old form. No
other rule has a baseline.

## What it does not cover

What a page says, as opposed to its form, stays the reviewer's: whether a contract's Meaning, Condition and
Complexity are true, whether a provider's page names the families it looks at, the costs of `## Provider` and
`## How it works`, the choice of static or dynamic, whether `## Satisfied by` lists every member. The headers are
read without a compiler: a class defined by a macro, a families line built by a metafunction and a provider whose
header defines it under another name are not seen. The programs are not compiled (`tools/run_blocks.py`), and the
placement of handles in them is `tools/lint_handles.py`'s.

`V1` knows a `[[nodiscard]]` by the name of the function: a program's call of another function of the same name, or
of a function that returns a `[[nodiscard]]` type (`async::operation`), is not told apart. `static_cast<void>(f())` is not read as a cast: the habit
could move to that spelling, and the review looks for it. `V2` follows a receiver
only as far as the program declares it, by its type or by `auto x = <a class, a static member or a function of a
module, or a member of an object the program declares>(…)`, and reads the class's `close()` in its header and in its
bases; a receiver it cannot follow — a parameter of a function, a member, an object made by a chain of calls, a name
the program defines itself — is passed, so a dropped `close()` the tool does not see passes, and `tools/run_blocks.py` does not see it either: a
dropped result compiles without a warning. The review checks the pages that close an object the program received
from elsewhere. Lifting the limit would take the compiler's view of each program (a build of the headers that marks
`expected` `[[nodiscard]]`, which gives a warning at every dropped result), which the tool does not call.

`private-reference` knows a citation by the words above: a decision told by a bare number, or words that speak to the
authors alone ("the last review", "a later package"), stays the reviewer's. `docs/STYLE.md` and the pages of
`docs/tools`, written for who works on the library, cite what they need and are not read for it.

A run without an argument and `--changed` read the pages in prose for `private-reference` alone: a change of one names
it. Of those of
`docs/garbage_collector`, `overview.md` and `how-it-works.md` give no finding; on 2026-11-07 `README.md` gave 3,
`alternatives.md` 1 and `diagnostics.md` 10 (backticks in a link's text, a header row not capitalised, a fragment),
left to the package that next changes them.

## Its test

`tests/tools/lint_docs_test.py`, the ctest `lint_docs_test` (label `tools`), writes a scratch tree — the headers of
core and of a module `demo` (a plain tag and a kinded one, a provider with a method page, an interface value, a
class that derives the provider and one that declares its families through a detail alias) and a passing page of
every kind — and runs the tool over it with `--root`: 0 findings, and so in three variants of it, the provider
derived through a base of `detail`, through an alias of `detail`, and core's provider through a base of
`sgcl::detail`. Then it makes each of 85 mistakes in a copy of the tree, one at a time, and the tool must report
exactly the pages and the rules the mistake names — among them a quoted include of a header of the tree in a names
block and in a program, the cast of a call, of a `[[nodiscard]]` call without its mark, of a parenthesised call,
expression or `close()`, the mark on a call that is not `[[nodiscard]]`, and a `close()` dropped for a receiver
declared by its type, by a function of the module, through a pointer and after `else`, an `async_close()` dropped, and
the citations of `private-reference`, each form, in a reference page and in the three places of prose a whole run
reads; a tree without `sgcl/` must end with status 2. Eight more variants pass: a quoted include of a header the program's
build makes, the marked cast, a variable cast also in parentheses and `typeid(void)`, a cast inside a string and a
comment, closes that are checked or return nothing or belong to a type the program defines, a tree whose
baseline lists the page, the same words where they cite nothing (in small letters, inside a name), and a citation in
`docs/STYLE.md`; `--update-baseline` is run on a tree and its rows compared. A page in prose,
`docs/garbage_collector/engine.md` with sections of its own and a program, given by name, gives no finding, nor does
the run of the whole tree beside it; seven mistakes in copies of it must each give its rule: a breadcrumb, a section
of a reference page and a second title (`prose-page`), a `(void)` cast (`V1`), a table whose header row is not
capitalised (`table`), a citation (`private-reference`), a fragment (`fragment`). `--tool PATH` runs another version of the tool on the same trees:
the version of 19ba6883d fails every case, since it has none of the rules of the families, and that of bb3d2ac71 the
three it did not decide — a group of core's provider that a core class with a base of `sgcl::detail` does not
derive, a provider page without `## Rules`, a page's line with a tag the header does not list; that of c720ca38c,
which read a page in prose as a class's page, fails the page in prose and its mistakes.

```sh
python3 -I tests/tools/lint_docs_test.py
```

## See also

- [How a page is written](../STYLE.md)
- [The tools](README.md)
