# How a page of the documentation is written

The rules for every page under `docs/` and the root `README.md`. A change to the documentation is checked against
every point here, not only the one that prompted it; an agent that touches a page reads this file first and leaves the
page satisfying all of it.

## 1. The pages and their order

### Files and directories

- A class has a directory `docs/sgcl/<module>/<class>/`: the class page is its `README.md`; beside it one page per
  public method, all overloads on one page named after it (`vector/insert.md`), the constructors on the page named
  after the class (`vector/vector.md`). A class without member pages (a struct of fields) has a page `<class>.md`
  without a directory.
- A non-member function that takes an object of the class (`erase_if` of a container) belongs to it: a page in the
  class's directory and a row in its `## Non-member functions`. One that takes none (`concurrent::intern_string`) is a
  free function, however close; the class page names it only in its description and `## See also`.
- A free function has its own page `docs/sgcl/<module>/<function>.md` in the form of a method page, without a
  directory, all overloads on it; the module's README lists it in its Functions table.
- `x` and `async_x` share one page named after `x`, titled `# sgcl::io::file::read, async_read`.
- An operator's page is named as cppreference names it: `operator_assign.md` (`=`), `operator_at.md` (`[]`),
  `operator_cmp.md` (`==` and `<=>`), `operator_call.md` (`()`), `operator_deref.md` (`*`, `->`),
  `operator_bool.md` (`explicit operator bool`), `operator_arith.md` (arithmetic and compound assignments),
  `operator_inc.md` (`++`, `--`), `operator_conv.md` (a conversion operator that mirrors no named function; one that
  does is on that function's page, titled `load, operator snapshot`). A hidden-friend operator is titled as a free
  function with the class in parentheses: `# sgcl::immutable::operator==, operator!= (sgcl::immutable::vector)`.
- A file name holds only letters, digits, `_` and `-`.
- An enumeration has a page without a directory: the names block, the description, a table `Value | Description` with
  every enumerator, an example, `## See also`.
- A constant or variable (`npos`, `this_thread`) has no page: a row, with its meaning, in a table of the declaring
  class's page or module's README. `config` keeps its one page with the table of its constants.
- A nested type has its own page named with a hyphen (`json-reader.md`); with methods, a directory of that name with
  the page as `README.md` (`map-builder/README.md`). Its breadcrumb runs through the enclosing class
  (`sgcl › immutable › map › builder`), its names block shows the nesting (`class map { public: class builder; };`).
- `begin` and `cbegin` share `begin.md`, titled `…::begin, cbegin`; likewise `end`/`cend`, `rbegin`/`crbegin`,
  `rend`/`crend`.
- A specialization with the primary's interface is a `## Specializations` section of the class page. One with an
  interface of its own has a hyphenated directory with its page as `README.md` and its method pages beside it
  (`atomic-tracked_ptr/README.md`).
- An alias over a template is documented under the alias's name (`string`); the template and the other aliases stand
  in that page's names block.
- A module's families: `docs/sgcl/<module>/family/`, a page per tag named after it (`family/text.md`), and
  `family/README.md`. A provider: in `docs/sgcl/<module>/mixin/`, a directory when its methods have pages
  (`mixin/container_ops/README.md`, `mixin/container_ops/contains.md`), else `mixin/<name>.md`; `mixin/README.md` lists
  the module's providers. A provider's methods are documented once, on its pages; the pages of deriving classes link
  to them.
- An interface value (`io::reader`) is a class: a class's directory and pages.
- `docs/sgcl/core/req/` holds the requirements that are not families (`declares`, `equatable`, `comparable`,
  `handle`), a page each, and `req/README.md`. No other module has `req/`; a family has no page under `req/` (DESIGN
  793).
- A page about a concept rather than a class (the hash ids) describes the declarations it covers under its rules and
  has no member tables; the members are on the class pages.

### Titles, navigation, links

- Above the title, the breadcrumb: names only, no template arguments. A method page
  `[sgcl](../../README.md) › [core](../README.md) › [vector](README.md)`; a class page
  `[sgcl](../../README.md) › [core](../README.md)`; a page without a directory `[sgcl](../README.md) › [core](README.md)`;
  a module page `[sgcl](../README.md) › core`. Family and provider pages run through their directory: a tag
  `[sgcl](../../README.md) › [io](../README.md) › [family](README.md)`; a provider
  `[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md)`; a provider's method
  `… › [mixin](../README.md) › [reader](README.md)`; the README of `family/`, `mixin/` or `req/` ends with the
  directory's name unlinked: `[sgcl](../../README.md) › [io](../README.md) › family`.
- The title is the fully qualified name with `sgcl::` (`# sgcl::net::http::client`; a header without a class the
  same: `# sgcl::txt::bidi`). A class template carries its primary template's parameters without defaults
  (`# sgcl::map<Key, T, Hash, KeyEqual>`), a function template those the caller writes (`# sgcl::make_tracked<T>`); a
  method `# sgcl::vector<T>::insert`; a tag `# sgcl::io::family::reader`, a kinded tag `# sgcl::family::contiguous<T>`,
  the families' README `# sgcl::io::family`; a provider with its header's parameters (`# sgcl::io::mixin::reader<D>`),
  the providers' README `# sgcl::io::mixin`; a requirement without its argument (`# sgcl::req::equatable`). A README's
  tables use the same names. Parameters are named as `std` names them (`T`, `Key`, `Hash`, `KeyEqual`, `Compare`,
  `Container`), in headers and pages.
- `<` and `>` of a title or a link's text are escaped in the source: `sgcl::vector\<T\>`.
- No HTML in a page.
- A link's text has no backticks: `[as_slice](as_slice.md)`.
- A link to a class with a directory names its `README.md`: `[vector](../vector/README.md)`, `[vector](README.md)`
  from its method pages.
- Every table has a header row naming its columns, each capitalised (`Parameter | Description`); never `| | |`.

### The page of a class

`README.md` of the class's directory, or `<class>.md` for a class without member pages. In this order; a section the
class has nothing for is left out:

1. The breadcrumb and the title.
2. The names block: a `cpp` block with the include line and the declarations, the class header first and the module
   header as the remark: `#include <sgcl/net/http/client.h>   // or <sgcl/net/http.h>`. No program or fragment between
   the title, this block and the description. A class declaring families shows its line in the class body after its
   first `public:`: `using families = sgcl::families<family::text, family::contiguous<char>>;`; a line written through
   a `detail` alias in the header is written out, a family listed only for some `T` in a comment (`// bytes when T is
   byte`) (DESIGN 793).
3. The line of box, on the page of a type holding a tracked word, directly under the names block, a blank line before
   and after, exactly `**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**`, bold, the
   link relative and always to `docs/sgcl/core/box/README.md`. A type holds a tracked word directly or through a
   member (a `tracked_ptr`, a `string`, a library container, a handle, an options struct holding a string, an
   `optional<string>`). A page of a type holding none says nothing about it. Whether a type holds one is decided from
   its code, never its page, and kept in `tools/box_types.txt`. `## Rules` does not repeat it.
4. The description: what the type is, how it differs from `std` and Go. Prose, no code.
5. `## Rules`: what an object may hold, what waits and what does not, what a copy and a move do; where it may live
   only where the line of box does not say it (a guard is an object of its scope).
6. `## How it works`, where the type's cost depends on its mechanism.
7. `## Template parameters`: a table. A container's `Hash`, `KeyEqual` and `Compare` say their call must be noexcept
   (rejected at compile time otherwise, `std`'s function objects taken as they are).
8. `## Member types`: `Type | Definition`.
9. `## Member objects`: the public fields, an options struct's fields, the settings, each with meaning and default.
10. `## Member functions`: tables without code, one row per function, its name linking its page, grouped as
    cppreference does: constructor, destructor and assignment first without a heading, then `#### Element access`,
    `#### Iterators`, `#### Capacity`, `#### Modifiers` or the groups the class has (cppreference's names first —
    `Lookup`, `Bucket interface`, `Hash policy`, `Observers` — an own name only where none fits: `New versions`,
    `Statistics`); then `#### From <provider>` per provider the class derives, named as a program names it under
    `using namespace sgcl;` (`mixin::container_ops`, `io::mixin::reader`), with one sentence linking its page and a
    table of the members it gives, each linking the provider's page of it. A member of the class's own stands in the
    class's group, not here. A provider that gives no member has no group (DESIGN 793).
11. `## Non-member functions`, `## Deduction guides`, `## Specializations`.
12. `## Complexity` and, for a container, `## Iterator invalidation`.
13. `## Example`, then `## See also`.

The class page has no code beside its members: their programs are on their own pages.

### The page of a method

1. The breadcrumb and the title.
2. The signatures in a `cpp` block, without the include line. Overloads are numbered by a right comment `// (1)` in
   one column per block: the longest declaration line of the block (template, name and continuation lines, without a
   trailing comment of their own) plus 4 spaces. The number stands on the line with the function's name, never on a
   `template<…>` or continuation line; a remark follows it (`// (2), implicitly declared`). An unnumbered declaration
   has no comment; a block of one declaration has no number. A signature over 100 columns breaks after its
   `template<…>`, the declaration below at the same column; without one, after a parameter's comma, the continuation
   aligned under the first parameter:

   ```cpp
   namespace sgcl::compress::sevenzip {
       expected<void, error> extract(string_view archive_path, string_view directory,             // (1)
                                     const options& o = {});
       async::task<expected<void, error>> async_extract(string archive_path, string directory,    // (2)
                                                        options o = {}) noexcept;
   }
   ```

   A `requires` clause naming a `detail` concept is left out and said in the description in words.
3. The description. Overloads with a sentence each are a numbered list (`1.`, `2.`); a sentence shared by several is
   a bullet with their numbers, `- (1–2) …`. The text refers to an overload as `(7)`.
4. `## How it works`, only where the cost depends on the mechanism.
5. `## Parameters`: `Parameter | Description`. Template parameters of the method (`InputIt`, `Pred`) are not
   described.
6. `## Return value`, `## Complexity`, `## Exceptions`: always there with the parameters, `None.` when there is
   nothing to say; a constructor has no `## Return value`. Where overloads differ, a bullet per overload or range
   (`- (1–2) Constant, …`), not aligned.
7. `## Exceptions`: a bullet list of what is thrown — the element's construction, copy and move, and the library's
   own (`length_error`, `out_of_range`, `invalid_argument`, …) — with, under it in prose, the state the object is left
   in; a single exception is one sentence. Not listed: running out of memory, managed or not (DESIGN 409), nor a
   container's `Hash`, `KeyEqual`, `Compare`. A function that cannot throw is declared `noexcept` (conditionally when
   it depends on `T`) and its Exceptions say `None.` or "What the copy constructor of `T` throws; none when it is
   noexcept."
8. `## Notes`, only when something is particular to the library.
9. `## Example`: one program.
10. `## See also`, ending with the link to the class page.

### How it works

A page whose cost depends on the mechanism (a coroutine, a wait or a synchronization, a container's layout and
growth, I/O, the collector, a streaming parser) has `## How it works` (on a method page between the description and
`## Parameters`, on a class page after `## Rules`), in prose:

- what happens when it is called: which thread runs what, what is queued or handed over, what is held and by whom,
  what is copied, what system calls are made;
- what it costs beyond the complexity (allocations or none, thread switches, system calls, copies) as upper bounds
  the library commits to ("no allocation per value", "at most one system call");
- when another function or type is the better choice, and why.

It names no `detail` type, function or variable and no step a later version may drop (a count of barriers, a field
written). A function with nothing to say here (a getter, a predicate, a plain value's constructor) has no such
section.

### The page of a family

`family/<name>.md`, in this order:

1. The breadcrumb and the title.
2. The names block: the include line of the module's `family.h` with the module's header as the remark, the tag in
   its namespace with its contract in a comment of a line or two:
   `struct reader;  // read(span<byte>) -> expected<size_t, error>, or async_read`.
3. The description, prose: what the members are, what a function over the family is for, static or dynamic by the
   criterion of MIXINS.md §3.
4. `## Contract`: `Member | Signature | Meaning | Condition | Complexity`, a row per required method, operator or
   field — the signature as a member declares it, `noexcept` where the contract asks it; the condition (always, one of
   two forms, optional); the promised complexity — and under it what the contract asks of `noexcept`.
5. `## Implications`: what the family implies and which imply it, and what a member of one is of the other; `None.`
   when nothing.
6. `## Provider`: its page and each derived form with its cost (shares or copies, what it allocates), the families it
   looks at and what changes, or that it looks at none; without shared code, `None.` and what a member gives itself.
7. `## Value`: for a dynamic family its interface value, linked, what it is made from, what it keeps, its cost per
   call, the callables that are members through the library's `family_traits`; for a static one, `None.` and why by
   the criterion of item 3.
8. `## The form of a function`: the full class, `const req::declares<F> auto&`, `req::declares<F> auto&` where it
   writes or consumes, a named template parameter where the type stands twice, by value in a sink or a coroutine; for
   a dynamic family the value, `const&` in a synchronous function, by value in a sink or a coroutine; a conjunction
   where the module has one; and how a test checks membership (`static_assert(req::declares<T, F>)` and its negation).
9. `## A class of the program`: how a class joins (the families line and the contract, with or without the provider)
   and how a type the program cannot change joins (one `family_traits` specialization).
10. `## Satisfied by`: the members, linked, one by implication said so; then "Not by …": the types that come close
    and are not members (a view, a `std` type, a class with the methods and no line).
11. `## Example`: a function over the family called with two members and a class of the program, printing what it
    shows. `## See also`, the module's families and the provider first.

It names no `detail` type and no step a later version may drop.

### The README of the families of a module

`family/README.md`, a README of a group (the README of a module's rules hold): the title `# sgcl::<module>::family`;
the names block `#include <sgcl/<module>/family.h>   // namespace sgcl::<module>::family`, every tag with its contract
in a one-line comment (core's also `families`, `family_traits`, `req::declares`); the description; `## The rules`: how
a class declares (one line, after its first `public:`), the form a function takes, a call's cost, the value or why
there is none, a class of the program and `family_traits`, a derived class, how a program writes the module's tags
under `using namespace sgcl;` (`io::family::reader`; a bare `family::` is core's), how a test checks; `## Families`,
`Family | Header | Description`, a row per tag of the module's `family.h`; `## What each class declares`,
`Class | Declares`, every class of the module with a families line, grouped where they declare the same;
`## See also`. Where a program declares its own family is said without recommending a place: a global `namespace
mixin` under `using namespace sgcl;` makes `mixin::` ambiguous, one in `sgcl::mixin` may meet a later library name.

### The page of a provider

A class page: the names block as its header declares it (`template<class D> class reader;`); the description: the
family it provides, linked, and which classes derive it; `## Rules`: what the class must give (the contract members it
calls, the message of its check when one is missing), that the class's own method hides the provider's, that `D` is
the final class, that the provider's copy is protected so the class copies as a whole, the families it looks at and
what changes, or none; `## How it works`: each derived form's cost where it depends on what the class gives;
`## Template parameters`; `## Member functions`, a row per method with its page; `## Non-member functions`, its
hidden-friend operators and what they ask of `T`; `## Example`, a class of the program deriving it; `## See also`, the
family first. How a function takes a member is on the family's page, never here.

### The README of the providers of a module

`mixin/README.md`: the title `# sgcl::<module>::mixin`; the names block with `// namespace sgcl::<module>::mixin`; the
description; `## The rules`; `## Mixins`, `Mixin | Header | Description`, a row per provider of `mixin/` with the
family it serves; `## Who derives what`, `Class | Mixin | What it gives the class`; `## See also`, the module's
families first. The families are listed only on `family/README.md`.

### The page of an interface value

A class page with:

- in the names block its families line and under it the line of box;
- in the description the family it erases, linked;
- in `## Rules`: what it is made from (a handle, its state bound, never the handle object; a `tracked_ptr`; a
  `unique_ptr` from `make_tracked` as a temporary; a temporary or a callable, copied into a managed object of its own; a
  type through `family_traits`) and that an lvalue of a plain object does not compile; what it keeps (its owner holds
  the object, so it may be a field, a capture, a coroutine parameter or sent to another thread; a cycle through it is
  collected); the empty value (default-constructed, from a null pointer or an empty handle: `operator bool` is `false`,
  every other operation but `==` throws `std::logic_error` at the call, an async form before its task is made; DESIGN
  781); that a copy is the same object and `==` compares objects; that it is not a handle, so no `atomic<…>` of it;
- in `## How it works`: its three words, one indirect call per operation (about 2 ns), the derived operations
  compiled once in the library and taking a class's own where it has one;
- in `## Member functions`: `#### Operations` (the contract's), `#### Derived operations`, `#### Observers`; a value
  of several families (`io::stream`) lists those its constructor asks for.

### The page of a requirement

A requirement of `core/req/`: the breadcrumb, the title, the names block (the include line, the declaration with what
it asks in a comment), the description, `## Satisfied by` (then "Not by …"), `## Notes` when there is something,
`## Example`, `## See also`.

### The README of a module

The `README.md` of a module's directory (`net/http/README.md`) or of a group of its pages (`core/family/`,
`core/mixin/`, `core/req/`); its names block names the namespace.

1. The breadcrumb and the title `# sgcl::<module>`.
2. A block with the module's header and namespace: `#include <sgcl/core.h>   // namespace sgcl`.
3. The description, two or three paragraphs: what the module is for and the idea it rests on.
4. `## The rules`, with subsections where a group of classes has rules of its own (`### Containers`).
5. The tables, the groups the module has, alphabetical within each: Pointers, Functions, Classes (interface values
   among them), the containers, Mixins (names without `mixin::`), Families (tags without `family::`), Requirements
   (core's only); columns `<Kind> | Header | Description`, the first named after what it lists (`Pointer`,
   `Function`, `Class`, `Container`, `Mixin`, `Family`, `Requirement`), never `Page`.
6. `## See also`.

A README has no programs and no comparisons; performance comparisons are on the module's `benchmarks.md`.

### The README of `docs/sgcl/`

The modules, alphabetical, `Module | Description`; a module's header and namespace are on its own README. The
conventions of the pages' programs are in `docs/README.md` ("Reading the code on the pages").

### The pages of `docs/tools/`

`docs/tools/README.md` lists the repository's tools, `Tool | What it checks`; each has one page: what it checks, how
it is run (command, options, exit codes, the time on the whole tree), how a finding is accepted or marked, what it
does not cover. Not reference pages: no breadcrumb, no class-page sections; every command shown works on the page's
branch.

## 2. A program

- Every example is a complete, short program with `int main`, about one thing; several short programs rather than one
  long one (a GET and a POST may share one under a screen). No fragment anywhere, under a signature or in a table.
- A program prints what it shows rather than asserting it: a fact about a type is printed as `true` or `false`
  (`println("{}", req::declares<point, math::family::vec>)`), and the output block says it.
- It compiles and runs as pasted, from the root of the tree, and prints what the page says.
- Includes: one header per module used, the module's umbrella — `sgcl/core.h`, `sgcl/io.h`, `sgcl/net.h`,
  `sgcl/net/http.h`, `sgcl/net/smtp.h`, `sgcl/net/tls.h`, `sgcl/concurrent.h`, `sgcl/async.h`, `sgcl/time.h`,
  `sgcl/encoding.h`, `sgcl/hash.h`, `sgcl/crypto.h`, `sgcl/compress.h`, `sgcl/codec.h`, `sgcl/slog.h`, `sgcl/math.h`,
  `sgcl/office.h`, `sgcl/txt.h`, `sgcl/immutable.h`, `sgcl/sim.h`. Never `sgcl/sgcl.h`, a class header or a header of
  a module the program does not name. Every used module is named, core too (`sgcl/core.h` for `range`, `thread`, `map`
  or another core name the others do not bring). Exceptions, core headers outside `sgcl/core.h`:
  `sgcl/core/mapper.h` for a view or mapper without format (through `sgcl/encoding.h` otherwise); beside
  `sgcl/core.h`, `sgcl/core/ranges.h` for `sgcl::views`/`sgcl::ranges`, `sgcl/core/utility.h` for `to_underlying`,
  `unreachable`, `byteswap` or the saturating and checked arithmetic, `sgcl/core/float16.h`,
  `sgcl/core/inplace_vector.h`, `sgcl/core/mdspan.h`, `sgcl/core/stacktrace.h` for what they declare (DESIGN 611);
  `sgcl/core/buggify.h` for `buggify`, `buggify_value` or `fault` without `sgcl/sim.h`. A program of `sgcl::sim`
  includes `sgcl/sim.h` and is built for the simulation variant (`--sim` in `tools/run_blocks.pages`).
  `sgcl/slog/audit.h`, beside `sgcl/slog.h`, for `slog::audit_file`, `audit_options`, `audit_report`,
  `verify_audit` (DESIGN 625). Opt-in headers included by name: `sgcl/time/message_dates.h` (dates and times as
  `txt::message_format` arguments), `sgcl/time/tzdata.h` (the built-in time-zone data), `sgcl/txt/names/<locale>.h`
  (the display names of a locale).
- sgcl include lines in alphabetical order of their paths (`sgcl/net/http.h` before `sgcl/net.h`), then the
  standard headers.
- `using namespace sgcl;` after the includes, and no directive of an sgcl module: other modules' names are written
  with their module (`net::http::client`). `using namespace std::chrono_literals;` is allowed for `5s`, `100ms`.
- A program names nothing from `detail`: what an example needs and the API does not give is a gap, reported and
  filled.
- A program keeps the rule of the handles ([the rules of core](sgcl/core/README.md#the-rules), rule 1; RULES 3.1): a
  `string`, a `vector`, a `slice`, an `io::file` or any other type holding a tracked pointer lives on the stack or in
  a managed object, never in one of the places RULES 3.1 lists; a `box` holds one there (a `box_ptr` or `root_ptr` a
  shared object).
- A counted loop is `for (int i : range(n))`; a compound condition, a step other than 1 or a counter changed in the
  body stays a `for` (DESIGN 118).
- An API with a fields struct is shown in designated-initializer form (`{.from = …, .to = …}`).
- Nothing the compiler converts by itself is written: no `*` on an `expected` passed on, no `slice<>(x)`, no
  `as_slice()`; `sgcl::tracked_ptr p = make_tracked<T>()`, not the type twice.
- A variable is not named after its type; a value is named by its type where `auto` would need a `*`.
- A call whose result the program drops is written plainly, never `(void)f(…)`: `(void)` stands only before a
  `[[nodiscard]]` result the program deliberately drops, the line ending with the comment `// nodiscard: <why>`
  (lint_docs V1). A writer's `close()` is where the first error of its writes surfaces (DESIGN 238), so a program
  that closes a writer checks it and shows the check:
  `if (auto done = w.close(); !done) println("{}", done.error().message());` or
  `println("{}", w.close().has_value());`; a `close()` whose result is dropped is a finding (lint_docs V2) (DESIGN 981).
- `force_collect()` appears only marked as optional, for demonstration.
- Comments short, two spaces after the code, or on their own line above the statement when the line would pass 100
  columns; none repeats what the line prints when an output block follows; none aligned to a far column. No program
  line over 100 columns.
- A program writing files does so in the checker's temporary directory (`--tmp` in `tools/run_blocks.pages`), never
  in the tree.

## 3. The output of a program

Directly under a program, by what it prints:

- **Determined**: the label `Output:` and a `text` block with the exact print, compared literally.
- **Varying but not the user's data** (time, ids, thread interleaving, a hash map's order, random bytes, the memory
  ceiling, the number of cores): the label `Sample output:` and a `text` block of one run, compiled and run, not
  compared. No sentence above the block says it varies.
- **May show the user's data** (a directory listing, home paths, the hostname, the environment): no output block;
  compiled and run.

The label is exactly `Output:` or `Sample output:` on its own line, then a blank line and a ```` ```text ```` block; no
other label, no note in it. A server's answer to a request: the label `A request to it:` with a `text` block of the
`curl` lines and their answers, and `Its output:` for what the server prints.

## 4. What the checker needs

`tools/run_blocks.py <page> --strict` compiles every program with `-Wall -Wno-unused-variable`, runs it and compares
its print with the `Output:` block. What a page's programs need — a fresh directory (`--tmp`), a local file server in
place of a URL (`--serve URL=FILE`), an echo server (`--echo URL`), a local TLS server (`--tls HOST:PORT`), a program
not to run (`--skip N`) — is one line per page in `tools/run_blocks.pages`, never a comment on the page. Under
`--strict` a page passes with `bad 0` and `unchecked 0`; a program the checker does not read (an unknown label) is
`unchecked`, which fails.

## 5. Checking a change

Before a page is handed in:

1. Every point of sections 1–3 holds for the whole page, not only the changed lines.
2. `tools/run_blocks.py <pages> --strict`, without `--changed`, over the changed pages and every page whose programs
   use a function or type the change touched (grep the names): `bad 0`, `unchecked 0`, `git status` clean apart from
   the pages. An unchanged program is run too: it may use code that changed.
3. `tools/lint_docs.py <page>` (or `--changed`): 0 findings. It checks the visible form of section 1 (breadcrumb,
   title and escaped `<`, HTML, link text and targets, table header rows, code fragments, overload numbering,
   sections and their order, a README's programs and table order, the line of box against `tools/box_types.txt`, the
   pages of a family, provider, interface value and requirement, the `#### From` groups, the families line, the forms
   of item 5) and, in the programs, a `(void)` before a call (V1) and a dropped `close()` (V2) of section 2. A
   finding on a page in the old form is fixed by moving the page to this form, never by changing the lint.
4. `tools/lint_handles.py <page>`: 0 findings (the rule of the handles in the programs, section 2).
5. `grep` for what the change removed (an old name, `sgcl/sgcl.h` in a program, a class header, a `The output:`
   label, a note in a label, a removed family form: `const mixin::x<D>&`, `req::declares<T, mixin::x>`, a module's
   `req::<family>`, `detail::Declares`, `mixin::mixin<`, a deleted provider) gives 0 over `docs/` and `README.md`;
   `detail::` in the page's programs gives 0.
6. What a page says about types (members of a family, a requirement satisfied, what a parameter takes) is checked by
   `static_assert`s in a scratch file. A new class page, or a class whose members changed, has its type decided from
   its header: one holding a tracked word, directly or through a member, a base or an alternative (a container of `T`
   whatever `T`), goes into `tools/box_types.txt` and its page gets the line of box; one holding none stays out, no
   line. A doubtful case is settled by the record layout (`clang++ -Xclang -fdump-record-layouts`, every member to the
   last word) or a Debug build constructing the type in `malloc` memory, where a `tracked_ptr` member's placement
   assertion fires.
7. The change touches only what it says: a relabelling changes labels, a comment change comments, a code change is
   announced. A program is not rewritten to make its output stable; section 3 covers that.
