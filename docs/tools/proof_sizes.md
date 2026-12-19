# The size obligations of a class's proof

`tools/proof_sizes.py` decides the arithmetic of sizes of a class's header, and of the source files that define its
members, for every capacity and every size at once (DESIGN 1297, 1298, 1337), where the domain program of the proof
reaches only capacities up to 4. It reads the bodies of the header and of each source file the facts name
(`source src/math/money.cpp`: the members defined there, the functions of its unnamed namespace by their names)
through clang's syntax tree, finds every place where a size is added, subtracted, stepped, indexed or
stored, writes each as a query over 64-bit words (`size_t`) and asks z3 whether it can fail. The facts a query may
use stand in a file beside the proof (for `inplace_vector`, `tests/containers/proof/inplace_vector.sizes`; for
`math::money`, `tests/math/proof/money.sizes`): what a
call leaves of the size, what a check guarantees after it returns, a loop's invariant, a helper's precondition, the
region a pointer addresses. Every fact names the step of the proof file that carries it (`-> <label>`), and the tool
checks each fact about a function of the header on that function's own body, so that a fact is proved where it can
be and argued in the proof file where it cannot.

## What it checks

The sites, in every body the facts' `filter` names:

- a `+` or `-` of sizes: the sum or the difference does not wrap;
- a count times `sizeof(T)`: the count lies within the slots (a bound on the count, so that every query stays
  linear and no product reaches the solver);
- a pointer step from the slots (`data() + k`, `begin() + k`, `p + k`, `p` of a pointer type) and a built-in index
  (`data()[i]`, `p[i]`, `a[i]`): within the region the pointer or the array addresses, and one past it for a step;
  `pos + k`, `pos` a pointer the facts index (`erase`'s), keeps `pos` at most the size and `k` at most what is left past
  it, so that the sum cannot wrap. That region is the slots, `N` elements, for `data()` and `begin()` of this object or
  of another of the class at the same `N`; an array's first declared extent (a local `T tmp[2]`, a member `T _v[N]`,
  2 rows of `T m[2][3]`), an array's under an alias (`using arr = T[3]`) and a parameter's that is a reference to an
  array (`T (&r)[4]`); for a local reference, what its initialiser addresses (a `T (&r)[8]` bound to
  `reinterpret_cast<T (&)[8]>(a)` is the cast's, untranslated, never 8); the count a `bound` line names for a pointer
  while nothing writes the pointer, or for a member of a base the template leaves dependent; and, for a local pointer
  made from one of these and never written, the region its initialiser addressed where it ran. Any other base is
  untranslated (`S2`) until a `bound` line names it: a pointer to an array (`T (*q)[3]`), a row of a two-dimensional
  array (`m[i][0]`), another object of the class at another `N`;
- a call the facts name as a region (a fill of bytes or of elements): the whole range within the region of the
  pointer it is given, read the same way (a cast to `void*` passed);
- the size stored: at most `N`;
- a call through this object of a function with a precondition (stated in the facts or by the asserts its body
  begins with): the precondition, with the arguments as they are before the call; the same call through another
  object (`small.unchecked_emplace_back(x)`) is no obligation of this object's size, so it is left untranslated and
  must be carried by an `argued` line (`S2` otherwise); a call of a function without a precondition
  (`other._shrink_to(0)`) is no site;
- a counted loop's step, and a loop's invariant at its entry and after each step;
- each return and the end of a function the facts describe: the size effect, the postcondition and the result they
  state;
- an index into another object by its `operator[]` (a `string_view`, a `span`, a vector named by a variable, a
  container of the standard's or the library's, or of this class where it is the library's): the index below that
  object's `size()`; a local vector made with a count (`vector<X> v(n)`) starts at `n`, and any use of it that may
  change its size reads it anew (the rule below). The `operator[]` of another class (a map's, which inserts, a
  program's, which may index anything) is untranslated (`S2`);
- an explicit conversion (`T(x)`, `static_cast`, a C cast) to an integer type of fewer than 64 bits, or to a signed
  one of 64 (`int32_t`, `uint32_t`, `int64_t`, `int`, …): the value fits; the target is read as the compiler resolves
  it, so a conversion to an alias (`using u32 = uint32_t; u32(x)`) is a site; one from a type whose every value the
  target holds (`int32_t` of an `int`, `int64_t` of an `unsigned`, a `bool`) is no site, and the sizes' own types
  (`size_t`, `ptrdiff_t`, the class's aliases of them) are none;
- a `substr` of a `std::string_view` or a `std::string` named by a variable, with a position: the position at most that
  object's `size()` (the standard throws `out_of_range` past it).
- an index of a signed integer type of at most 32 bits (`int`, `int32_t`, `short`) into an array a variable's
  declaration gives its extent (a table: `constexpr int64_t Pow10[19]` at namespace scope, a local `Powers[23]`): from
  0 to below the extent (DESIGN 1574). The index reads literals below 2^31, locals and parameters nothing writes after
  their declaration (a local the body assigns, in an arm of an `if` or anywhere, is none), members of this in a
  `const` member function (below), widening conversions among those types, unary minus, `+` and `-`; its facts are
  the signed comparisons of the same values in the conditions of the path (the conjuncts of each enclosing `if`, and the negation of an `if` before it whose arm returns), each read as a 64-bit
  two's-complement word, where no sum of a few such values wraps. Any other signed index stays untranslated (`S2`), an
  index into a row of a two-dimensional array or through a pointer among them.

  A member of this is one value for the whole of a `const` member function's body only where the tool shows that the
  body writes nothing but its own objects: its locals and its parameters held by value that are not `static`, their
  parts, and the temporaries it makes. No relation of classes is asked: an object of any class may be written where
  the body can name it, so what is shown is that it can name none. The tool reads every node of the body and of its
  parameters in clang's dump (its kind; an expression's type and value category; a declaration's type, every `const`
  as clang prints it at every level) and refuses the member, the index staying untranslated (`S2`), where the body
  holds:
  - a template's pattern (a member function template, an abbreviated one, a member of a class template: the dump
    gives the pattern no mangled name) or a dependent node or type (a generic lambda's body): an instantiation's
    body is not read apart from its pattern;
  - a `co_await` or a `co_yield`, after which other code runs before the body goes on, or inline assembly;
  - a `const_cast`;
  - an lvalue whose type is not `const` and that names no object of the body's own: a global, a static, a member
    reached through anything but `this`, the object of a pointer or of a reference (`*p`, `r`, `p->x`), a call's
    result, a default argument; through `this`, a `mutable` member or a reference;
  - a declaration or an expression whose type holds, at any level clang prints, a pointer or a reference to an
    object that is not `const`: a parameter `note&`, `note* const`, `int&`, a local pointer or reference, a
    range-for's hidden reference, a structured binding, an exception caught by reference, a cast's result (a C cast
    or a `reinterpret_cast` that drops `const`, an integer cast back to a pointer), a call's result; a pointer into
    the body's own objects (an array of the body decayed, its address, a step from it) is none;
  - an object held by value (a local, a parameter, a temporary) whose class holds such a pointer or reference at any
    depth: a `std::span<note>`, a `std::pair<note*, int>`, a lambda's capture by reference, a class with such a
    field. The tool reads the classes from clang's record layouts of the unit (one more run of the compiler over the
    header or the source file the body stands in, made once per file and only where a body holds an object of a
    class and nothing else refused it; every complete class with its fields' canonical types); a class the layouts
    do not show, or a unit whose layouts the compiler does not give, refuses the member.
  Where none stands, every read of the member in the body is one free value, bounded by the comparisons of the path.
  What a function the body calls does inside its own body is not read: that is the limit stated under "What it does
  not cover".

Each query is asked twice: first the facts alone, which must have a model (facts that contradict each other would
make every obligation hold of nothing), then the obligation's negation, which must not.

What a query assumes beside the facts file, each sound for its reason:

- A `pre` line of a public member is its caller's precondition, the "must" of its page, assumed at the member's
  entry; inside the header it is an obligation at every call of the member through this object. A `pre` line states
  only what a caller owes: a fact the member's own body establishes is no precondition and gets no `pre` line.
- The condition of an assert, after it: an assertion build stops there otherwise. An assert the body begins with is
  also the function's precondition, an obligation at each call of it through this object; one later in the body
  (`erase(first, last)`'s `first <= last` of two computed indices) is its caller's precondition and checked at no
  call. An assert is known by the C library's function its macro calls (`__assert_rtn`, `__assert_fail`, …, names
  the implementation reserves), never by a text. A call finds its function by name alone (the dump names no
  declaration a call reaches): where bodies of one name, overloads or a class of the name in another namespace, begin
  with different asserts, no precondition is the call's, which is left untranslated (`S2`).
- Another object's `size()` is one value from its read to the next place it may change, where it is read anew. That
  place is every use of the object's name the tool does not know to read it alone: an argument of any call (a call
  taking it by `const` reference among them, whose callee may keep its address), its own member calls other than the
  read-only ones, another container's member taking it (`w.swap(v)`), the left side of `=` or of a compound assignment,
  a reference or a pointer bound to it, its address, a member reached through it or through a pointer to member, a cast
  that is no copy of a kind other than to its own class or a base (a template's dependent cast, a reinterpretation), and
  any use in a lambda's body, which runs at a later call. A cast to a reference of its own class or a base
  (`static_cast<std::vector<int>&>(v)`, an lvalue or an xvalue: the compiler gives an expression no reference type, it
  records the value category), a branch of `?:` and the right side of a comma are the object itself, judged by what is
  then done with them. The uses read alone, none of which can change a size: a read-only member call (`size`, `empty`,
  `data`, `begin`, `end`, `front`, `back`, `at`, `find`, `substr`, …) of a container of the standard's or the
  library's, an index into one (a map's `operator[]`, which inserts, is none), such a container copied by its copy
  constructor, into a variable of such a type, a number or `auto` (never a reference) or given to a parameter by value
  (the copy reads the source; a class of the program's copy may keep its source's address; a variable of a dependent
  type, `T` or `decltype(auto)`, may be a reference; in a template, only a parameter of a member of this class, whose
  overloads the dump holds, a free function's call finding others by argument-dependent lookup), the range of a range-for (its reference serves `begin()` and
  `end()` alone), a comparison, a lambda's capture (its body judged at each use there), a cast that is a copy (a
  prvalue), and any use of a `const` container or scalar (a change of one is undefined; a class of the program may hold
  a `mutable` member its `const` members change). A type is read through its aliases
  (`using ints_ref = std::vector<int>&` is a reference). Another object's `size()` is kept from read to read only for
  a container of the standard's or the library's and for the class at this `N`, whose `size()` reads its state; a
  program's class's may answer another value at each call, so each read of it is a new value. A change of this object's size reads every other object's
  anew, since it may be the same object, but for a local or a parameter by value, which never is. An object that is not
  the function's own (a reference's, a pointer's, a member's, a global's), or one of its own that such a use let escape
  (a reference bound to it, its address, a call given it), may change at any code that runs: a call, an operator of a
  class, a constructor, `new`, `delete`, `co_await`, a temporary's destructor at the end of its statement, a member's
  default initialiser, the initialisation of an aggregate or an array of a type that may be a class, and the end of
  braces holding an object of a class or a reference bound to a temporary, whose destructor runs; a read-only member
  call of the standard's and the library's containers (one that compares elements, `find` or `compare`, only of a text,
  whose characters run no code of the program), an index into a container, a view's construction (`std::span`,
  `std::string_view`; a program's class named `span` runs its constructor), a call the facts name `keeps` and
  `std::move` run none. Inside one expression a read may come after a change the same expression makes
  (`v[2] = (v.clear(), 1)`), so there each read of what it may change is a new value. A loop's condition, body and
  increment run again after a pass, so before the loop the size of every object any of them may change is read anew,
  never the value read before the loop; after the loop it stands as it stood then.
- This object's size changes at a call the facts name (`size-effect`, `mutating`), at a call through another object that
  changes a size (it may be this one), and where `*this` was given away (bound to a reference or a pointer, given to a
  call) or a lambda whose body changes the size was made: from there on at any code that runs. Where the size member's
  address is taken, a reference is bound to it or it is written other than by a store that is a statement of its own,
  the size is a new value at every statement and every read of the function. A call's `post` line reads the size before
  the call, as its `size-effect` does; a call whose arguments may change the size gives neither.
- Each declaration of the function is its own variable: a local that shadows another, one of a sibling block of the
  same name, one that shadows a constant of the source, each takes its own value, never the other's. A parameter
  keeps its name, the facts' way to name it; a fact line naming a local the function declares twice is refused, the
  one exception an `assume` line that says it holds of each: `assume f each 2 (bvule places (_ bv2147483647 64))`
  is one fact per declaration of every local it names that `f` declares more than once, and is refused where `f`
  declares another number of it, so that a declaration added later fails the record until the fact is read against
  it (an assume is the one fact the tool does not check, so it widens only where its line says so).
- A variable the body writes after its declaration is not translated (its facts would go stale after the write), nor
  one written under another name (a reference bound to it, its address taken, a call given it by reference), but
  for a variable written only by the increment of a `for` loop, which is a fresh value in each loop and after it,
  and one written only by plain `=`, each write a statement of its own directly in braces that run whole once
  entered, which takes each value it is given (the two arms' values joined after an `if`). A write that is an arm's
  bare statement (`if (c) x = i;`), a part of an expression or an initialiser (`size_t y = (x = i);`) or a condition
  leaves the variable untranslated, and so does one under a loop, a lambda, a `switch` (a case label jumps past it, a
  `break` leaves before it), a `try` block or its handlers (a throw leaves before it) or a statement expression.
- The body is walked in the order control runs it. Each arm of an `if` (its init statement and condition variable
  first), each loop's body and each statement under a label is walked as a statement of its own, so its size effect,
  its return and its check count wherever it stands. A `switch`'s case starts from the state at the `switch`, never
  from the case before it, and the state after the `switch` is the same: what a case checked or changed holds at no
  other case and not after it (the size and other objects' sizes are read anew where a case changes a size). A
  lambda's body runs when it is called, so it is walked with the function's entry facts alone, its size and other
  objects' sizes read anew and the variables given values by `=` unknown. A function with a `goto` or a label, a
  `setjmp`, or a case label inside a statement of its `switch`'s braces is decided nowhere: each of its obligations is
  untranslated (`S2`) until it is argued. A `co_await` changes no order: the frame goes on after it or is destroyed.
- What an arm of an `if` learned (the conditions of the checks it passed) stays after the join as an implication of the
  arm's condition, a fresh flag where the condition does not translate. The condition is read as it stands at the `if`,
  before either arm writes a variable it reads; the joins of variables and of the size are written over the same term.
  Where the condition does not translate and both arms go on, that term is one fresh flag of this walk of the `if`, so
  every variable after it takes its value from one and the same arm: a join assumes only that the program took one
  path, never which (an arm that leaves joins nothing; a nested `if` and a sibling one take flags of their own; a
  loop's body is walked once, as one pass, so no two passes share a flag).
  The implication holds in the braces that hold the `if`, from the `if` on, and nowhere else: not at a later case of a
  `switch`, not after a lambda's body or a `try` block, and after an enclosing `if` only as part of what that `if`'s own
  arm learned. So does what a call's size effect states (the new size and any condition on the size before the call) and
  what a loop with an `invariant` line leaves at its exit (the invariant over the size and the counted variable there,
  and the loop's condition negated): each holds where the call or the loop ran. Only what defines a fresh name and
  nothing else holds throughout the function: a new size's bound `N`, the joins of a variable's and of the size's
  values. What a loop's body learned holds at its step, which then runs after the whole body (a loop with no `continue`;
  with one, the step has only what held at the body's start); what a `try` block learned holds after the `try` where
  every handler ends (a throw or a return), and nowhere after it where a handler goes on, the size after it then being
  the block's or the handler's.
- A check that throws or returns (`if (c) throw …;`, a source's way of stating a precondition) gives not-`c` after it
  in every build; it is no obligation at the member's callers, since a broken one throws and is not undefined.
- The standard's own: `o.find(x)` and `o.rfind(x)` of a text (`std::` or `sgcl::` `string`, `string_view`,
  `string_slice`) give `npos` or a position below `o.size()` for a character, at most `o.size()` for a text (an empty
  one is found at the end: `t.rfind("")` is `t.size()`), of any other type nothing; `npos` named with such a class and
  its namespace (`std::string_view::npos`) is the largest `size_t`, another class's `npos` an unknown constant; `o.empty()`
  is `o.size() == 0`; `N` is the capacity where it is the template's parameter; a constant of a source's unnamed
  namespace of a size type, named bare, is its value, unless another variable, member or enumerator of the unit has
  its name (a class's static member, another namespace's variable), which a body's lookup may find first: the dump
  names no declaration a reference reaches, so the tool counts them, a local of a body it reads excepted (a local of
  another function, in the unit's headers too, counts: weaker); another constant is an unknown value of its own
  declaration, two of one name in two namespaces two values.
- A `result` line gives its call's result as a fresh name and holds wherever the function goes on, so it must define
  that name alone: for every size and every argument some result meets it, which z3 decides before the run. A line
  that says more (`(bvult {r} {0})` says the argument is not zero) is `S7` and not used.
- A `keeps` line names calls that change no object's size but through the arguments they are given, carried by a
  premise as an `argued` line is: such a call runs no code for the rule above, so the size of an object it is not
  given stays (`erase(c, value)` reads `c.size()` after its call of `inplace_remove_value`, which is given `c`'s
  elements and not `c`, by the premise of `T`'s operations).
- An `assume` line: a fact over a function's parameters and locals, assumed throughout it and of every value a
  variable it names is given, carried by a premise or an `argued` step as an `argued` line is. Each value is the
  one a declaration or an assignment gives, the fact's other names read at their values there, and the fact joins
  that path's context (an arm of an `if` carries it past the join as what the arm learned). An assume may add what
  the tool cannot see, never deny what it can: where the path's context with the fact has no model (a fact false of
  a value the tool translated, `k = 20` under `k <= 10`), that is an `S8`, and the sites after it are not reported
  as held (DESIGN 1574).
- A `bound` line gives the count of elements a pointer or a member addresses, carried by its step: `bound f.p <count>`
  is the pointer `p` of the function `f` alone; `bound p <count>` is every function's pointer of that name and the
  member of that name (`bound _items N`). A bare name is thus a statement about every pointer the header's bodies
  name `p`: a local `T* _items` of another buffer would be checked against `N`. For a pointer named by a
  declaration it is read only while every use of the pointer reads it alone; for a member of this it is read wherever
  the member is named, writes included.
- A `region` line names a call that writes a range, called through `this` or free:
  `region <call> <pointer> <count> bytes|elements`, the two arguments by their positions from 0, `bytes` where the
  unit is left out. A count of elements is the argument as written; a count of bytes is read by its text:
  `sizeof(T)` is one element, `k * sizeof(T)` is `k`, `sizeof(this->_raw)` is the slots, and any other spelling is
  untranslated (`S2`).

| Code | Finding |
|---|---|
| `S1` | A counterexample: an obligation that fails for some capacity and size, or a query z3 left undecided |
| `S2` | A site the tool neither translates nor finds carried by an `argued` line |
| `S3` | An `argued` line that names no site the tool leaves untranslated, a site z3 decides included |
| `S4` | The run did not fit its caps: nothing decided |
| `S5` | Facts with no model at a site: the obligation there would hold vacuously |
| `S6` | A call of a function of the header that changes the size (it stores it, or calls one that does) with no size effect and outside the `mutating` line |
| `S7` | A `result` line that says more than its result: for some size and arguments no result meets it; the line is not used |
| `S8` | An `assume` fact false of the value a declaration or an assignment gives: the path's context with it has no model, so every later site of the path would hold of nothing |

## Running it

```sh
python3 -I tools/proof_sizes.py tests/containers/proof/inplace_vector.sizes
python3 -I tools/proof_sizes.py tests/math/proof/money.sizes
```

`--z3 PATH` names the solver (`z3` on the `PATH`, else Homebrew's, otherwise), `--z3 none` runs as on a machine
without it (status 77); `--front DIR` puts a
directory before the tree in the include path (another version of the header); `--smt FILE` writes the queries;
`--mem-mb` (4096) and `--cap` (600 s) cap the one z3 process, which is killed past either, and each query has 60 s;
`--root`, `--cxx` and `--cxx-flags` as the other tools. Exit 0: every obligation holds; 1: findings, a line each;
2: a facts file or a header it cannot read, or a fact without its label; 77: no z3 on the machine, said in a plain
sentence, nothing decided. The ctest `inplace_vector_proof_sizes` runs it over the tree, skipped with that sentence
where z3 is missing: 117 sites, 105 obligations decided by z3 in about 3 to 5 s, 12 sites carried by 10 `argued`
lines, the tool's process at about 150 MB, about 5 s in all. `money_proof_sizes` reads the header and the source: 54
sites, 35 decided by z3 in about 1 s, 19 carried by 13 `argued` lines (the scan of `parse`, whose positions its loops
write, and the positions `allocate` sorts), 3 `assume` lines, about 22 s under load, nearly all of it the
compiler's parse of the source.

## A finding

An `S1` is a defect of the header or a fact missing: the counterexample names the site and the values. A fact is
added only where the proof file carries it, with its label, and the tool then checks that fact on its function's
body. A site the tool cannot translate (a difference of iterators of another type, a distance of a range) is
carried by an `argued` line naming the function and the step that argues it; an `S3` says such a line outlived its
site. The line's text is matched to the site's with all whitespace removed from both, so a line carries a site the
source writes over several lines, and a text that differs by anything else carries nothing. An `argued` line carries only a site the tool leaves untranslated: a site z3 decides stays with z3, so that no
line of prose hides an obligation the solver refutes, and `tools/proof_check.py` (`K9`) holds every `argued` line
to a premise or an `argued` step of the proof file, never a step another part checks. Nothing is marked in the
header.

## What it does not cover

- The facts themselves are chosen by the author: the tool proves each fact about a function of the header on its
  body and checks that the facts have a model together, but a fact about a call outside the header (the standard
  library's) is taken as given, and its step is the reviewer's.
- What lies outside sizes: the values of elements, their lifetimes, the state a throw leaves; the contracts and the
  domain decide those.
- A product of two sizes other than a count times `sizeof(T)`: such a site is untranslated (`S2`) until it is
  argued.
- A call through another object, a variable written after its declaration (in a loop, or by `++`), a value of a
  call the facts do not describe (`a.error().offset()`), a `bool` used as a number, an index into an object the tool
  does not name (`units[order[k]]`) and a difference of iterators: each is an untranslated site, so what the proof
  says of it is prose, an `argued` step the reviewer judges.
- What a function that a `const` member function's body calls does inside its own body: it may write the object
  through a global or a static it names itself, through a pointer it reads from what it is given (`this`, a `const`
  reference), or by casting away the `const` of what it is given; the member then stays one value for the caller's
  body and its table read may be called holding. Seeing it would take reading every called body in turn; the
  premise that no function the body calls writes the object stands until then.
- Signed values beyond the table index: a signed value is read only as the index into a table of declared extent
  and in the comparisons that bound it; a signed value of 64 bits, a member read in a function that is not `const`
  (another call may write it) or in a `const` one whose body may write more than its own objects (above), a
  multiplication and a conversion between signed and unsigned leave that index
  untranslated, as every other signed site is (a conversion's own site, `int32_t(x)`, is read as before).
- What a source file's members do to values that are not sizes: money's amounts are decimals and big integers,
  exact at every size, and its obligations are only the positions in a text, the counts of parts and the narrowing
  to fixed widths; the arithmetic of the amounts is the contracts' and the domain's, over the premises about
  `decimal`.
- A class whose size lives elsewhere than in the class (a handle's state in `src/`, written by another thread): the
  tool reads one function's body at a time on one thread, and its facts about another object's size hold only
  between that object's changes on that thread.
- A class whose sizes are fields other than one size (a ring's head and tail, a table's buckets): the model is a
  container's, one size `s` against a capacity `N` with the size effects of calls; such fields have no `size-effect`
  form and their sites stay untranslated until the facts can name fields.
- A coroutine member: `co_await` and `co_return` are not translated (a `co_return` is no end the facts' size effect
  or result is checked at), and this object's size read before a suspension is taken as unchanged after it, though
  another task or thread may change it while the frame waits; such a fact holds only as far as an `argued` step
  says. Another object's is read anew after a `co_await` unless it is the frame's own and no use let it escape.
- A public member's precondition and an assert's condition, assumed as said above: whether every caller in the
  program meets them is the program's (a debug build stops at the asserted ones).
- `++`, `--` and a compound assignment of a size are no sites: `i += k` may wrap unseen; the variable is untranslated
  after it, so no later site reads a wrong value of it, but the wrap itself is not checked.
- A map's `operator[]`, which inserts, and the `operator[]` of a class of the program are no index the tool reads:
  untranslated (`S2`), an `argued` line's to carry.
- An `invariant` line over a variable the body writes: the line's name reads the variable's value at the loop's
  entry, so the invariant says less than its author may mean; it is held to that meaning, never to a stale value.
- The rule of uses is conservative: a call taking an object by `const` reference, any code an object of another
  function may reach, and the end of braces holding an object read the sizes they may reach anew, where the program
  may know they keep them; such a site is `S1` until the facts or the code say more.
- What it assumes of a type's text. A type is read as the compiler resolves it (an alias or a typedef seen through:
  `size_type`, `size_t` and `unsigned long` are one type, a local `using size_type = int` is an `int`); a template's
  dependent type is printed as written, and then a name is taken for no more than it spells. The standard's and the
  library's types are known by their names with their namespace (`std::vector`, `std::string_view`, `std::span`,
  `sgcl::inplace_vector`, …; libc++'s and the library's inline namespaces are passed): a class of the program named
  like one of them in its own namespace (`app::span`, `app::string_view`) is a class of the program, and so is an
  unqualified name in a dependent type (weaker: its uses may change a size). The class of the facts is known by its
  name, unqualified or with its header's namespace, with `N` its second template argument: another `N`, another
  namespace's class of that name or a type holding it (`std::vector<tiny<T, N>>`) is another class; a first argument
  holding a comma or a bracket (`tiny<std::pair<A, B>, N>`) is read as another class too (weaker). A desugared spelling that
  lost a namespace is not read as one. Clang up to 21, Apple clang 21 among them, gives a qualified name in a
  template's pattern a desugared spelling without its qualifier (`const other::tiny<T, N>` desugars to
  `const tiny<T, N>`), and every clang prints a name seen through an alias as written where the alias was declared
  (an alias template `other::tiny_al<T, N>` desugars to `tiny<T, N>` under clang 23 too). The tool keeps the
  written spelling where the desugaring only dropped qualifiers; where the desugared spelling holds a template-id
  with no qualifier, a name seen through an alias whose declaration the same dump holds is read from that
  declaration, printed as written (`const oth` of `using oth = other::tiny<T, N>` reads `const other::tiny<T, N>`;
  `const self` of `using self = tiny;` reads the injected class name, the class), and any other such template-id (an
  alias template, an alias declared outside the dumped declarations) has no known namespace and is no class nor a
  type of the standard's or the library's (weaker). A using-declaration of another namespace's class of the name
  anywhere in the run's dumps (`using other::tiny;`, which makes `tiny<T, N>` that class in its block) makes no
  unqualified spelling of the name the class, in the whole run (weaker: an unqualified spelling of the class itself
  in another function is read as another class too); one of the class's own namespace changes nothing. Until package
  1663 an index below another namespace's `tiny`'s size held under Apple clang, and through an alias template or a
  using-declaration under clang 23 too. An array whose
  extent is spelled `N` is taken to hold the capacity's count of elements, and `sizeof(T)` is read by its text as
  the size of one element, `T` being the template's parameter, which no declaration inside the class may shadow. The
  words are LP64's (`unsigned long` is `size_t`): where `size_t` is another type (Windows, a 32-bit target) `size_t`
  is no size and its sites are `S2`, but a variable declared `unsigned long`, 32 bits there, is still read as a
  64-bit size: the tool's results hold for LP64 targets alone. `std::move`, `std::forward`, `std::addressof`,
  `std::launder`, `std::as_const`, `std::to_underlying` and `std::is_constant_evaluated` are taken to run no code,
  known by the text `std::` before the name: a namespace `std` nested in one of the program's would pass as the
  standard's. The read-only members (`size`, `find`, …), the size member `_size`
  of this class and the calls the facts name (`noreturn`, `size-effect`, `pre`, `result`, `keeps`, `mutating`) are
  matched by their names: the dump names no declaration a call reaches, so a function of the program with such a name
  is read as the one the facts mean, which is the facts' own premise. The header's bodies are those whose qualified
  name holds a `filter` name (the compiler's filter), so a class of another namespace with the class's name in the
  same header is read too; its sites are checked as the class's, which only adds obligations.

## Its test

`tests/tools/proof_sizes_test.py`, the ctest `proof_sizes_test` (label `tools`), writes a scratch tree with a small
class template and its facts and holds the tool to sixty-one cases, each one change and the status and findings it
must give exactly: a check that lets a full vector through, an assert removed, an untranslated site with and without its
`argued` line, a site written over two lines carried by an `argued` line written on one (holding) and by one whose text
differs by more than white space (`S2`, and `S3` for the line), a stale `argued` line, an `argued` line over a site z3 refutes (the `S1` stays), a call with a
precondition through another object with and without its `argued` line, another object's size read again after it
changed, a parameter written after a condition on it, a variable written only by its loop's increment, facts that
contradict each other, an undescribed call that changes the size and the same call named, a fact without its label, no
z3 (status 77 and its sentence), z3 under a cap of 5 MB (`S4`), a lambda made after a check of the size and called after
the size changed (`S1` in its body), an arm's bare statement that changes the size (`S1` after it), and a size effect
that states a condition on the size before the call, read after the call (holding) and in the other arm of the `if` that
holds the call (`S1`), in the body of a loop with an `invariant` line (its step holding) and in a `try` block whose
handler rethrows (holding after the `try`); this object's size changed where no call through this shows it, by a lambda
made before a check of the size and called after it, by `*this` given to a function, by a call through a pointer to this
and within the statement that reads it, a store of the size after another object's was checked, and a `post` line read
with the size before the call (each an `S1`); the size changed through a reference bound to its member or through its
address (`S1`); an index into a local array of two elements (`S1`), into a local pointer made from the slots (holding)
and into the same pointer after a step (`S2`); the facts once read from a type's text: a row index of a two-dimensional
array checked against its columns, local and member (`S1`), and against its rows (holding), a pointer to an array and a
reference cast to a larger array (`S2`), a reference to an array, a parameter's and a local's, and an array under an
alias (holding), another object of the class at another `N`, a class of that name in another namespace, written and
under an alias, through an alias template and after a using-declaration in the body (the name, and an alias of
it), and a vector of the class bounding an index into the slots (`S1`), the same class under an alias (holding), a statement holding the text
`__assert` that is no assert, a local named like the size member and a block-scope `size()` (`S1`), a `pos + k` that
wraps under `pre` lines over words (`S1`) and a `pos + 1` of a size (holding). A second scratch tree holds a class whose
members are defined in a source file, and a hundred and seventeen cases more: every obligation of the source holding; the right side of an `||` taken out, `find`'s
`npos` no longer checked, an arm of an `if` giving a variable a value past the text, a vector made with a count one
short, a constant raised past what a conversion to `uint32_t` holds, an arm's check taken out before the join and an
`assume` line taken out (each an `S1` at the sites it guarded); a conversion that widens (no site); the facts without
their `source` line (`S3`); a write that is an arm's bare statement and one inside an initialiser (`S2`, the variable
untranslated); an else arm writing a variable of the condition, so that the then arm's check holds only where the
condition held at the `if` (`S1`); a `substr` whose position lies past the text's end and one (`S1`); a write after a
case label and one in a `try` block after a call that may throw (`S2`); a `goto` past a check (`S2`, the function
decided nowhere); a check under one case and an index under another, and a case after a case that returns (`S1`); the
else arm of an `if` with an init statement and the body of a `do` loop and a coroutine member's body (`S1`); a check
under an `if` read again after it, in the function's braces and through two nested arms (holding), and the same check
read after it where the `if` stood in another `if`'s arm, under a case, in a lambda's body never called or in a `try`
block left by a throw (`S1`); a loop with an `invariant` line read inside the arm that holds it (holding), and after
that arm or after the `switch` whose case holds it (`S1`); a counted loop whose body checks its variable before the
step, without a `continue` (holding) and with one before the check (`S1` for the step); a vector's element written in a
loop (holding) and the same with the vector cleared after the write (`S1`); a vector made with a count changed other
than by a member call through its own name, in a loop and in straight code: a reference bound to it, a call taking it by
reference, an assignment, another vector's `swap` taking it, a call that kept its address, a destructor at the end of a
block, a change in the same statement or in an `if`'s condition, under a case, in one arm of an `if`, in a `try` block,
before a lambda reading it is called and in a loop before its exit (each an `S1`), its uses that read it alone
(holding), and a vector by reference after another's change and after any call (`S1`), with no code between and with the
call named `keeps` (holding); a declaration read of another of the same name (a nested one, a sibling block's, one
shadowing the source's constant) and a scalar written through a reference, by a call, or a global written by a call
(`S1` or `S2`); a for loop's increment and a range-for's range (their sites read); a counted variable written besides
its step or given to a call (no counted variable); `find` of a type that is no text (no fact); a `result` line that says
more than its result (`S7`, the line unused) and one that defines its result alone (holding); a vector changed through a
cast to its reference and moved out through a cast to `&&` (`S1`) and copied through a cast to a `const` reference
(holding); an escaped vector cleared by a temporary's destructor at the end of its statement, by a local's at the end of
braces, by a temporary bound to a reference at its braces' end, by a member named `find` of a class of the program,
through the right side of a comma, through a pointer to member, by a `const` object's member writing its `mutable`
vector and through a reference under an alias's name (each an `S1`, the `const` object's index `S2`: a program's
`operator[]` is no index the tool reads); and the facts once read from a name's text: an `int` under the alias
`size_type` (`S2`), a program's class named `span` whose constructor clears an escaped vector, its `string_view`'s
`find`, its `npos`, `rfind("")` of a text, its `operator[]`, a conversion to an alias of `uint32_t`, two constants and
two globals of one name in two namespaces, a class's static member named like the unnamed namespace's constant and a
`size()` that answers another value at each call (each an `S1`, the `operator[]` an `S2`); a local declared in two
sibling blocks with no fact (`S1`), with an `assume … each 2` line (holding), with one too weak for the second index
(`S1` there), with a plain `assume` line or a wrong count (status 2, the refusal naming the form); an index by a
`const` local with no fact (`S1`), a fact of it applied to its value (holding), and to a value it refutes (`S8`, and `S5` for the index), redundant (holding),
after an assignment and through an arm of an `if` (holding); the joins of an `if` whose condition does not translate
writing two variables (holding where both arms keep the difference, `S1` where one breaks it, in a sibling `if`, in a
nested one and an `S2` in a loop); and a table of 19 read at a signed member in a `const` function, under the
conjuncts of the `if` around each read and an `if` before that returns (holding), with its guard one past the end, its
lower test one below, or the `if` before no longer returning (each an `S1`); the same read where the body may write
more than its own objects (each an `S2`, the index untranslated): a non-`const` reference to the class, a
`const_cast` of this, a `const` pointer to a non-`const` object, a pointer to a pointer, a non-`const` global, a
global pointer, the class's own member pointing to the class, a span's element written and the span handed to a
call, a call returning a reference and one returning a pointer, a global of a class derived from it calling its own
member, a pointer to a base whose virtual function the class overrides, a reference to an `int`, a pointer to
`unsigned char`, a `mutable` member a `const` member function writes, an `int` local an arm of an `if` assigns after
the checks or one assigned past the extent in straight code, a member function template with its explicit
instantiation, an abbreviated template, a generic lambda, a global of a class holding the class by value, a
parameter, a local from a call, a temporary and a local one level deeper of a class holding a pointer, a lambda
capturing a local and one capturing a global by reference, a C cast and a cast through an integer that drop
`const`, inline assembly, a `co_await` between the check and the read, a default argument naming a global, a default
member initialiser taking a global's address, a range-for's hidden reference, a structured binding by reference, a
pair holding a pointer given to a call, a static local pointer, a static member, a local reference, a pointer to
member applied to a global, an exception caught by reference and a global of another class written; and the read
beside a `const` reference and a span of `const` objects of the class, beside by-value locals the body writes (an
`int`, an array handed to a call, a struct of `int`s), beside a call that names no object and a call of a `const`
member function of this, the one limit above (holding). Beside the cases, and with no compiler, the test holds the
reading of a type to the spellings Apple clang 21 and clang 23 give in a template's pattern (`other::tiny<T, N>`,
`sgcl::tiny<T, N>`, an alias of each and of the injected class name, with and without its declaration in the dump,
an alias of an alias, an alias template, the names after a using-declaration, a size type, a class of the library): none of
another namespace's is read as the class under either compiler, the class's own written forms are (package 1663;
on the tool before it, Apple clang's `const tiny<T, N>` for `const other::tiny<T, N>` was the class). The cases run
eight at a time, each in its own tree; the test takes about 16 to 25 s under a load of 53 to 65 on 24 cores.

```sh
python3 -I tests/tools/proof_sizes_test.py
```

Beside its test, [its verdicts are held against runs](proof_sizes_exec.md) (DESIGN 1384): generated classes over the
forms of the tool's lists that its page names, each in a variant true by construction and one false, the tool run over
them and the same code run in a build that stops at each kind of failure; a "holds" where a run stops is a wrong proof,
and so is a site the tool lists nowhere where a run stops; the ctest `proof_sizes_exec` fails on either.

## See also

- [The tools](README.md)
- [The verdicts checked by execution](proof_sizes_exec.md)
- [The tie of a class's proof](proof_tie.md)
- [The check of a proof file](proof_check.md)
