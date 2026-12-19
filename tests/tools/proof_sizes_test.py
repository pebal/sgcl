#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/proof_sizes.py (DESIGN 1298, part 4).

A scratch tree holds a small class template `tiny<T, N>` (sgcl/core/tiny.h: a
size, back() under an assert, push() behind a check that throws, drop() and
a helper storing the size) and its facts (tests/tiny.sizes). Each case
changes one thing in a fresh copy of that tree and wants the tool's status
and findings, exactly:

  clean        nothing changed: status 0, every obligation holds
  check_off    push's check lets a full vector through: S1 (the index, the helper's precondition)
  assert_off   back() without its assert: S1 (the difference wraps, the index)
  untranslated a difference of pointers, no argued line: S2
  argued       the same, carried by an argued line: status 0
  stale        an argued line naming no site: S3
  over_decided check_off's change and an argued line naming the index z3 refutes: the S1s stay, and S3 for the line
               (an argued line carries only a site the tool leaves untranslated; DESIGN 1298, fix round 1)
  other_call   a call of a member with a precondition through another tiny: S2 (no obligation is made of it)
  other_argued the same, carried by an argued line: status 0
  argued_lines a difference of pointers written over two lines, carried by an argued line written on one: status 0
               (DESIGN 1574: the match keyed the text with its spaces removed and its newline kept, so no line carried it)
  argued_differs the same with an argued line whose text differs by more than whitespace: S2, and S3 for the line
  other_size   another tiny's size read again after a call that changes it: S1 (the read is a new value)
  written      a parameter written after a condition on it: S2 for the sites that read it (its facts went stale)
  loop_var     a variable declared before its for and written only by its increment: decided in the loop (the
               index holds), unknown after it: S1 for the difference after the loop
  loop_stale   a fact about such a variable from before its loop, used inside it: S1 (the fact is stale there)
  vacuous      facts that contradict each other: S5 for the sites they reach
  missed       a call of a member that changes the size, undescribed: S6
  described    the same call named in the mutating line: status 0
  unlabelled   a fact without the step that carries it: status 2
  no_z3        z3 not found: status 77 and the plain sentence that nothing is decided
  not_fit      z3 under a cap of 5 MB: S4, the run did not fit, nothing decided
  lambda_later a lambda made after a check of the size, called after the size went to 0: S1 for its body's index and
               difference (DESIGN 1337, fix round 2: the body was walked with the facts of the place it is written)
  bare_arm_size `if (all) _set(0);`, an arm's bare statement that changes the size: S1 for size() - 1 after it (the
               size effect of a bare arm was never applied)
  effect_held  a call whose size effect states s < N before it and s + 1 after it, then _v[size() - 1]: holds
  effect_in_arm the same call in one arm of an if, _v[size()] in the other: S1 (DESIGN 1337, fix round 4: the
               effect was a fact of the whole function, so the else arm read s < N)
  effect_in_loop the same call in the body of a loop with an invariant: the invariant holds again at the step, by
               the effect in the body's braces
  effect_in_try the same call in a try block whose handler rethrows, _v[size() - 1] after the try: holds, the
               block's facts going on where every handler ends
  lambda_grows a lambda whose body calls _bump, made and called after the check of the size: S1 for _v[size()]
               after the call and for the body's _bump() (its precondition at any size); a control, holding on
               a17f112a4's tool as well, which took the statement making the lambda for the change
  lambda_called the same lambda made before the check and called after it: S1 for _v[size()] after the call (DESIGN
               1337, fix round 6: a lambda's call is an operator, no call through this, so the size the check
               learned held)
  this_passed  *this given to a function after the check: S1 for _v[size()] after the call
  this_pointer the same object reached by a pointer, p->_bump(): S2 for the call of a member with a precondition
               through another object, S1 for _v[size()] (the call was read as no call at all)
  other_store  this object's size stored (_size = 0) after another tiny's was checked: S1 for o.size() - 1 (o may be
               this one)
  same_statement_size _v[size()] = (_bump(), x): S1 for the index, read after the call in the same statement; the
               call's precondition holds (read in the one call that changes the size, before its change)
  post_before  a post line whose {s} is the size before the call (s < N), its size effect s + 1: S1 for _v[size()]
               (the post was read with the size after the effect, so it said s + 1 < N)
  this_alias   `size_type& n = _size; n = 0;` after a check that the size is not 0: S1 for size() - 1 (DESIGN 1337,
               fix round 7, the review's R6-D3: a member of this was read as no change whatever was done to it)
  this_address the same through `size_type* q = &_size; *q = 0;`: S1 for size() - 1
  local_array  an index i < N into a local `T tmp[2]`: S1 for tmp[i] (R6-D4: every built-in index was checked against
               N, the slots)
  pointer_held a local pointer made from the slots `T* q = _v`, an index i < N into it: holds (its region read where
               it is made)
  pointer_written the same pointer stepped by `q = q + 1` before the index: S2 for q[i] (a pointer written has no
               region the tool knows) and for q + 1 (a sum of what is no size)
Facts the tool once took from a type's or a name's text (DESIGN 1337, fix round 8; rv_* the review's R7-D1 and R7-D2
cases as its probe wrote them):
  rv_array2d   `T m[2][3]`, an index i < 3 into its rows: S1 for m[i] (the last bracket, 3, was read) and S2 for
               m[i][0] (a row's region is none the tool reads)
  array2d_row  the same with i < 2: m[i] holds, S2 for m[i][0] (a control)
  rv_array_ptr `T (*q)[3] = &a`, an index i < 3 into q: S2 for q[i] (a pointer to an array: q addresses one array,
               its region untranslated) and for q[i][0]
  member2d     a member `T _w[2][N]`, an index i < N: S1 for _w[i], S2 for _w[i][0]
  array_ref    a parameter `T (&r)[4]`, i < 4: holds (a control: the reference names its array)
  ref_local    a local `T (&r)[4] = a` of `T a[4]`, i < 4: holds (a control: its initialiser's region)
  array_ref_cast a local `T (&r)[8] = reinterpret_cast<T (&)[8]>(a)` of `T a[2]`, i < 8: S2 for r[i] (its type was read)
  array_alias  `using arr = T[3]; arr x`, i < 3: holds (the alias seen through; S2 on 0c6272d2f's tool)
  rv_other_n   `const tiny<T, M>& o`, an index i < o.size() into the slots: S1 for _v[i] (o's size was bounded by
               this object's N)
  rv_same_n    `const tiny& o`, the same: holds (a control: the injected class name is the class at N)
  other_ns     `const other::tiny<T, N>& o`, another namespace's class of the name: S1 for _v[i] (status 0 under
               Apple clang 21, whose desugared spelling `const tiny<T, N>` dropped the namespace; package 1663)
  other_ns_alias `using oth = other::tiny<T, N>; const oth& o`: S1 for _v[i] (the same through an alias)
  alias_template `const other::tiny_al<T, N>& o`, an alias template of another namespace: S1 for _v[i] (status 0
               under clang 23 too, whose desugared spelling is `const tiny<T, N>`; package 1663, fix round 1)
  using_decl   `using other::tiny; const tiny<T, N> o{}` in the body: S1 for _v[i] (status 0 under both compilers
               before package 1663's fix round 1: the unqualified spelling was the class)
  using_decl_alias the same through `using al = tiny<T, N>;`: S1 for _v[i]
  vector_of_class `const std::vector<tiny<T, N>>& vs`, i < vs.size(): S1 for _v[i]
  same_alias   `using self = tiny; const self& o`: holds (the alias seen through; S1 on 0c6272d2f's tool)
  assert_spelled `if (!(i < N && "in range")) tiny_note("__assert");`, no assert: S1 for _v[i] (a dump holding the
               text "__assert" was read as an assert)
  local_size_store a local `size_type _size` written `_size = N`: S1 for size() - 1 (it was read as the size stored)
  block_size   a block-scope declaration of a free `size()` called in the check: S1 for _v[i] (the text `size()` was
               this object's size)
  pos_wrap     `pos + k` with `pre` lines pos <= s and pos + k <= s over words: S1 (the sum's wrap was not checked)
  pos_integer  `pos + 1` of a `size_type pos` below N: holds (a sum of sizes; S1 on 0c6272d2f's tool, which read
               any `pos` as a pointer)

A second scratch tree holds a class `note` whose members are defined in a
source file (sgcl/core/note.h, src/core/note.cpp, DESIGN 1337): a text read
through a string_view's size, empty(), operator[] and find(), a constant of
the source's unnamed namespace, a variable given its value in the arms of an
if, a vector made with a count, a conversion to uint32_t, a fact learned in
one arm of an if whose condition the tool does not translate, and an
assumed fact (`assume`) about a parameter:

  src_clean      every obligation of the source holds: status 0
  src_or_off     the text's emptiness no longer checked (the right side of an ||): S1 for t[0] and t.size() - at
  src_npos_off   find's npos no longer checked: S1 for sp + 1, marks[sp] and t[sp] twice
  src_join_off   one arm gives the variable a value past the text: S1 for t.size() - at
  src_vector_off the vector made with a count one short of the index: S1 for marks[sp]
  src_narrow     the constant raised past what uint32_t holds: S1 for the conversion
  src_widening   a conversion to int32_t of an int (the same width and sign): no site, no finding (DESIGN 1337)
  src_branch_off the arm's check taken out: S1 for t[at] after the join
  src_unassumed  the assumed fact taken out: S1 for k + 1
  src_unnamed    the facts without their source line: nothing of the source read, S3 for its argued line
  src_bare_arm   `if (i < 100) x = i;`, an arm's bare statement: x untranslated, S2 for t[x] (DESIGN 1337, fix
                 round 1: the tool kept x's old value and called t[x] decided)
  src_in_expression `size_t y = (x = i);`, a write inside an initialiser: S2 for t[x] and the sum (the same)
  src_else_writes_condition the else arm writes x of the condition `x < 3`: the then arm's check of i holds only
                 where x < 3 held at the if, S1 for t[i] (the tool read the condition with the else arm's x = 0
                 and wrote the implication as a fact)
  src_substr     substr's position past the text's end and one (the std throws out_of_range there): S1 for
                 t.substr(i + 2, 1), t.substr(i, 1) holds (DESIGN 1337, fix round 1: no site before)
  src_switch_write a write after a case label: y untranslated, S2 for t[y] (DESIGN 1337, fix round 2: the walk
                 took y = 0 as run whenever the switch ran)
  src_try_write  a write in a try block after a call that may throw: the same
  src_goto       a goto past the check of the text's size: S2 for t[5], a function with a goto or a label
                 decided nowhere (the walk took the check as passed on the goto's path)
  src_case_fact  a check under one case, an index under the default: S1 for t[5] (the check was read at the
                 default as well)
  src_case_after_return a case after the one before ended in a return: S1 for its t[5] (the walk stopped at the
                 return and never read the next case)
  src_if_init    an if with an init statement: S1 for t[i] in its else arm (the arms were taken by position and the
                 else arm never read)
  src_coroutine  a coroutine member: S1 for t[i] in its body (the compiler's statement around the body was taken for
                 no body, and the coroutine never read)
  src_do_body    a do loop: S1 for t[i] in its body (its condition was walked as the body, the body never)
  src_each_none  a local k declared in two sibling blocks, an index by it in each, no fact: S1 for t[k], t[k + 1] and
                 k + 1 (DESIGN 1574)
  src_each       the `each 2` assume line bounding k: one fact per declaration, status 0
  src_each_short an `each 2` fact enough for t[k] and not for t[k + 1]: S1 at the second declaration's index alone
  src_each_plain the plain assume line over k: status 2, the refusal naming the `each` form
  src_each_count `each 3` where the function declares k twice: status 2, the refusal naming both counts
  src_pin_none   `const size_t k = i;`, t at least 12 long, t[k], no fact: S1 (DESIGN 1574)
  src_pin        the same with `assume pin (bvule k (_ bv10 64))`: the fact holds of k's value i there, t[k] holds (it
                 was a fact of k's declaration key alone, never of the value the reads take: S1)
  src_pin_false  `const size_t k = 20;` under that fact, t at least 12 long: S8 for the fact, S5 for t[k] (a false
                 fact of a translated value would make the path's sites hold of nothing)
  src_pin_redundant `const size_t k = 5;` under it: the context already proves it, status 0
  src_pin_assign `size_t k = 0;` then `k = i;` under it: t[k] holds; src_pin_assign_false `k = 20;`: S8, S5 for t[k]
  src_pin_arm    k declared with a value the tool does not translate, given i in one arm of an if: t[k] holds after
                 the join (each value under the fact, the arm's carried past the join)
  src_tie        an if on a condition the tool does not translate whose then arm writes a = 1 and b = 3 (both 0
                 before): t[b - a] holds, b - a holds (DESIGN 1574: each variable's join took its own `or`, and z3
                 took a = 1 with b = 0, S1 for both)
  src_tie_broken the then arm writes b = 0: S1 for b - a and t[b - a] (a path where it wraps)
  src_tie_else   both arms write a and b, b - a in {2, 0}: holds; src_tie_else_broken the else arm's b below its a: S1
  src_table      a const member function reading a table of 19 by a signed member: Ten[-_scale] under _scale <= 0 and
                 an if before that returns for _scale < -18, Ten[_scale] under `_on && _scale <= 18` after an if that
                 returns for _scale <= 0: both decided, status 0 (DESIGN 1574: such an index was untranslated, S2)
  src_table_past the guard `_scale <= 19`: S1 for Ten[_scale]; src_table_low the test `_scale < -19`: S1 for
                 Ten[-_scale]; src_table_open the first if no longer returns: S1 for Ten[_scale] (a negative index)
  src_table_write the reviews' reads past the table (fix rounds 1 to 3): a const body that may write anything but its
                 own locals held by value (a non-const reference, pointer, pointer to pointer, global, global pointer,
                 own member pointer, span's element and span handed to a call, a call's reference, a derived class's
                 global, a base pointer, an int reference, an unsigned char pointer, a mutable member; a member
                 function template, an abbreviated template, a generic lambda, a global of a class holding the class
                 by value, a by-value parameter, local or temporary of a class holding a pointer at depth one or two, a
                 lambda's capture by reference, a C cast, a cast through an integer, inline assembly, a co_await, a
                 default argument, a default member initialiser, a range-for's reference, a structured binding by
                 reference, a pair of a pointer, a static local, a static member, a local reference, a call's pointer, a
                 pointer to member, a catch by reference, another global), and an int local an if's arm assigns or one
                 assigned after the comparisons: S2 for each read; a const reference, a span of const objects, by-value
                 locals the body writes, a call of a const member of this and a call that names no object hold (the
                 last two the page's limit)
  src_tie_leaves the else arm returns: the then arm's values alone go on, holds as before the change
  src_tie_sibling two ifs on two conditions, one writes a, the other b: S1 (no flag ties two ifs)
  src_tie_nested an inner if on another condition writes b inside the outer then arm: S1 (the inner flag is its own)
  src_tie_loop   an if in a loop's body whose arms write a alone or b alone, t[b - a] after it: not held (a pass's
                 values from an earlier pass are unknown, no flag ties two passes)
  src_arm_held   `if (i < 100) { if (i >= n) return 0; }` in the function's braces, then `i < 100` known again:
                 n - i holds, by what the arm learned
  src_arm_carried the same check in both arms of an if nested in that arm: holds, the inner if's implications
                 carried on by the outer one's
  src_arm_nested the same if inside the arm of `if (i == 1)`: S1 for n - i (DESIGN 1337, fix round 3: what an
                 arm learned was a fact of the whole function, read on paths that never ran the if)
  src_arm_switch the same if under one case of a switch: S1 for n - i
  src_arm_lambda the same if in a lambda's body never called: S1 for n - i
  src_arm_try    the same if in a try block after a call that may throw: S1 for n - i
  src_step_plain a counted loop whose body returns when j >= 1000: ++j holds at the step, by the body's check
  src_step_continue the same with a `continue` before the check: S1 for ++j (DESIGN 1337, fix round 5: the step read
                 the body's check, which the `continue` passes by)
  src_pass_held  a vector made with 5 elements, v[2] written in a loop: holds on every pass
  src_pass_changed the same with v.clear() after the write: S1 for v[2] (fix round 5: the second pass read the size
                 from before the loop)
  src_loop_held  a loop with an invariant (i <= 4) under `if (i < 3)`, n - i read inside that arm after it: holds
  src_loop_in_arm the same loop, n - i read after the if: S1 (DESIGN 1337, fix round 4: what the loop left at its
                 exit was a fact of the whole function, read where the loop never ran)
  src_loop_in_case the same loop under one case of a switch, n - i read after the switch: S1

A vector made with 5 elements whose size changes other than by a member call through its own name (DESIGN 1337, fix
round 6, the review's R5-D1; each read v[2] or v[3] past a vector a run had emptied):
  src_pass_alias a reference bound to it before a loop, r.clear() in the loop after v[2]: S1 for v[2]
  src_pass_ref   drop_all(v), a call taking it by reference, in the loop: S1 for v[2]
  src_pass_assign v = std::vector<int>() in the loop: S1 for v[2]
  src_pass_swap  w.swap(v), another vector's member taking it, in the loop: S1 for v[2]
  src_line_ref   v[2], drop_all(v), v[3] in straight code: S1 for v[3] alone
  src_line_swap  v[2], w.swap(v), v[3]: S1 for v[3] alone
  src_line_alias r.clear() through a reference to it, then v[2]: S1
  src_line_read_only the uses that read it alone (an index, size() and data(), a copy by its copy constructor and by a
                 parameter by value, a range-for's range, a lambda capturing it whose body reads it alone, called):
                 v[2] and v[3] hold, status 0
  src_kept_by_call keep(v) keeps its address, its size checked again, then clear_kept() clears it: S1 for v[3] after
                 that call, v[2] before it holds
  src_refs_other a vector by reference checked, b.clear() of another by reference (b may be a): S1 for a[2]
  src_refs_held  the same with no code between the check and the index: holds
  src_refs_code  may(0), a call of any function, between them: S1 for a[2] (it may reach a)
  src_refs_keeps the same with `keeps may` in the facts: holds
  src_same_statement v[2] = (v.clear(), 1): S1 for v[2] (read after the clear in the same statement)
  src_cond_change `v.size() == 5 && (v.clear(), true)` as an if's condition, v[0] in its arm: S1
A declaration's value read of another of the same name (each called t[1] or t[64] decided for a short t):
  src_shadow_nested a const k = 1 checked, then a nested const k from a call: S1 for t[k]
  src_shadow_sibling the same with the two in sibling blocks: S1 for t[n]
  src_shadow_constant a local `most` shadowing the source's constant 64: S1 for t[most]
The parts of a loop the walk never read, a scalar written under another name, and two facts the tool gave too
freely:
  src_inc_site   a for loop's increment j = j + 2: S1 for its sum
  src_range_site a range-for over t.substr(i + 1): S1 for the position and the sum
  src_written_alias k = 0 written through a reference r = 100: S2 for t[k] (it read t[0])
  src_written_by_call the same through bump_ref(k), a call taking k by reference: S2
  src_counted_reset `++j, j = 0` as a loop's increment: no counted variable, S1 for j - i (it read j >= i)
  src_find_other find() of a type that is no text: no fact of its result, S1 for t[p]
  src_result_leak a result line `{r} < {0}`, which says the argument is not zero: S7 and the line unused, S1 for i - 1
                 on the path that never called it
  src_result_defined `{r} <= {0}`, which defines {r} alone: i - some(i) holds
  src_cast_ref   `static_cast<std::vector<int>&>(v).clear()` before v[2]: S1 (DESIGN 1337, fix round 7, the review's
                 R6-D1: a cast was read as a copy unless its type ended in `&`, which no expression's type does)
  src_cast_move  v moved out through `static_cast<std::vector<int>&&>(v)` before v[2]: S1
  src_cast_copy  a copy made through `static_cast<const std::vector<int>&>(v)`: v[2] holds (a cast to a reference
                 is judged by what is done with it)
  src_temp_dtor  a temporary `killer{h.q}` whose destructor clears v, which escaped by its address: S1 for v[2] (R6-D2:
                 a temporary's destructor at the end of a statement was no code)
  src_local_dtor the same destructor at the end of braces: S1 for v[2] (a control: so it was)
  src_ref_temp   a temporary bound to a const reference, destroyed at its braces' end after find read the string's
                 size: S1 for s[r] after the braces
  src_find_runs  a member `find` of a class of the program that clears the escaped v: S1 for v[2] (a read-only name
                 ran no code whatever its class)
  src_comma      `(void(i), v).clear()`: S1 for v[2] (the right side of a comma was a use of the comma alone)
  src_member_pointer v.clear() called through a pointer to member: S1 for v[2]
  src_const_mutable a const object of a class whose const member clears a mutable vector: S2 for b[2] (every use of a
                 const object was read-only; since fix round 8 a program's operator[] is no index the tool reads, and
                 the class's size() a new value at each read)
  src_ref_typedef a reference to v under an alias's name (`using ints_ref = std::vector<int>&`), cleared: S1 for v[2]
                 (the reference was seen by the spelling of its type)
The other ends of a stored size and of a counted variable, each read where it may have changed:
  src_switch_ref drop_all(v) under one case, v[2] after the switch: S1
  src_arm_ref    drop_all(v) in one arm of an if, v[2] after it: S1
  src_try_ref    drop_all(v) in a try block whose handler returns, v[2] after the try: S1
  src_refs_destructor a block whose object's destructor clears a vector by reference: S1 for a[2] after the block
  src_lambda_reads a lambda reading v[2], called after v.clear(): S1 in its body
  src_after_loop v cleared in a loop and its size read after the clear, v[2] after the loop: S1
  src_neg_after_change `if (v.empty() || (v.clear(), false)) return 0;`, v[0] after it: S1 (the negation was read
                 after the if, of the size after the clear)
  src_counted_by_call bump_ref(j) in the body of j's loop: no counted variable, S2 for j - i
  src_global_written a global size checked, may(0) called, then t[limit]: S2 (the call may write the global; it was
                 one value throughout the function)
Facts once taken from a type's or a name's text (DESIGN 1337, fix round 8):
  src_alias_signed `using size_type = int; const size_type j = i;`, j < 5 checked: S2 for t[j] (an int read as a size
                 by its alias's name)
  src_view_program `app::span<int> s(h.q)`, a class of the program whose constructor clears the escaped v: S1 for
                 v[2] (a class named `span` in any namespace was a view, run no code)
  src_find_program `app::string_view`'s find: no fact of its result, S1 for t[r] (a type naming a text type anywhere
                 was a text)
  src_npos_program `r == app::marks::npos`: no npos, S1 for t[r] (any `X::npos` was the largest size_t)
  src_find_empty `t.rfind("")`: at most the size, S1 for t[r] (a needle of any length gave a position below it)
  src_index_program a program's `ring` whose operator[] reads past its array: S2 for g[4] (every operator[] was an
                 index against the object's size())
  src_narrow_alias `using u32 = uint32_t; u32(i)`: a site, S1 (a conversion was a site by its spelling)
  src_two_constants `la::lim` and `lb::lim`: two values, S1 for t[i] (one variable by the name)
  src_two_globals `ga::s` and `gb::s`: two strings, S1 for s[r] (one object by the name)
  src_member_constant a class's static `least` beside the unnamed namespace's: the member's, S1 for t[40]
  src_size_program a program's `size()` answering another value at each call: S1 for t[c.size()] (its read was kept)

Besides the cases, `resolved` (package 1663) holds the tool's reading of a type to the spellings each compiler gives
(the dumps of Apple clang 21 and Homebrew's clang 23 of `other::tiny<T, N>`, `sgcl::tiny<T, N>`, an alias of each
and of the injected class name, with and without the alias's declaration, an alias of an alias, an alias template,
the names after a using-declaration): none of another namespace's reads as the class, under either compiler, and the
class's own written forms do; it needs no compiler. On the tool before the package, `const other::tiny<T, N>`
desugared to `const tiny<T, N>` read as the class.

  tests/tools/proof_sizes_test.py [--cxx CXX] [--cxx-flags FLAGS] [--z3 PATH] [--keep DIR]

The exit status is 0 when every case passes, 77 (skipped) without a clang or
without z3 (said so)."""
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
TOOL = os.path.join(TREE, "tools", "proof_sizes.py")

HEADER = """#pragma once
#include <cassert>
#include <cstddef>
namespace sgcl {
    [[noreturn]] void tiny_full();

    template<class T, size_t N>
    class tiny {
    public:
        using size_type = size_t;
        size_type size() const noexcept { return _size; }
        T& back() noexcept {
            assert(size() != 0 && "tiny::back: empty");
            return _v[size() - 1];
        }
        void push(const T& x) {
            if (size() == N) {
                tiny_full();
            }
            _v[size()] = x;
            _set(size() + 1);
        }
        void drop(size_type k) {
            if (k > size()) {
                tiny_full();
            }
            _set(size() - k);
        }
    private:
        void _set(size_type n) noexcept { _size = n; }
        T _v[N];
        size_type _size = 0;
    };
}
"""

FACTS = """# the facts of tiny<T, N>
header sgcl/core/tiny.h
filter tiny
noreturn tiny_full -> P1
size-effect _set (= {s1} {0}) -> P2
pre _set (bvule n N) -> P2
"""

OTHER_CALL = """        T& first_of(tiny& o) noexcept { return o.back(); }
    private:"""

OTHER_SIZE = """        size_type rest(tiny& o) {
            if (o.size() != 0) {
                o.drop(o.size());
                return o.size() - 1;
            }
            return 0;
        }
    private:"""

WRITTEN = """        size_type after(size_type j) const noexcept {
            if (j < size()) {
                ++j;
                return size() - j - 1;
            }
            return 0;
        }
    private:"""

LOOP_VAR = """        size_type fill(const T& x) {
            size_type i = 0;
            for (; i < size(); ++i) {
                _v[i] = x;
            }
            return size() - i;
        }
    private:"""

# two shapes the walk in the order of the braces once called decided (DESIGN 1337, fix round 2): a lambda's body
# walked with the facts of the place it is written, though it runs after the size changed, and an arm's bare
# statement that changes the size, whose size effect the walk never applied
LAMBDA_LATER = """        T& last_then_clear() {
            if (size() == 0) {
                tiny_full();
            }
            auto last = [this]() -> T& { return _v[size() - 1]; };
            _set(0);
            return last();
        }
    private:"""

BARE_SIZE = """        size_type cut(bool all) {
            if (size() == 0) {
                tiny_full();
            }
            if (all) _set(0);
            return size() - 1;
        }
    private:"""

LOOP_STALE = """        void spread(const T& x) {
            size_type i = 0;
            if (i < size()) {
                for (; i != N; ++i) {
                    _v[size() - 1 - i] = x;
                }
            }
        }
    private:"""

GAP = """        size_type gap(const T* a, const T* b) const noexcept { return size_type(b - a); }
    private:"""

# a site the source writes over two lines (DESIGN 1574)
GAP_LINES = """        size_type gap(const T* a, const T* b) const noexcept { return size_type(b -
                                                                                a); }
    private:"""

# a size effect that states a condition on the size before the call (the form of inplace_vector's emplace_back
# lines): it holds where the call ran, in its braces and after them only through the arm's implication (DESIGN 1337,
# fix round 4: a fact of the whole function, so the else arm read the then arm's s < N and called _v[size()] decided
# for a full tiny)
BUMP = """    private:
        void _bump() noexcept { _set(size() + 1); }"""
BUMP_FACTS = "size-effect _bump (and (bvult {s} N) (= {s1} (bvadd {s} (_ bv1 64)))) -> P2\npre _bump (bvult s N) -> P2\n"
EFFECT_ARM = """        void put2(const T& x, bool more) {
            if (more) {
                if (size() == N) {
                    tiny_full();
                }
                _bump();
            } else {
                _v[size()] = x;
            }
        }
""" + BUMP
EFFECT_HELD = """        void put3(const T& x) {
            if (size() == N) {
                tiny_full();
            }
            _bump();
            _v[size() - 1] = x;
        }
""" + BUMP

# what holds where the effect's braces go on: a loop's step after its body (the effect of a call in the body), the
# path after a try whose every handler ends (the effect of a call in the block)
EFFECT_LOOP = """        void fill2(size_type n) {
            if (n > N - size()) {
                tiny_full();
            }
            for (size_type i = 0; i < n; ++i) {
                _bump();
            }
        }
""" + BUMP
EFFECT_LOOP_FACTS = BUMP_FACTS + "invariant fill2 (and (= {size} (bvadd {s0} i)) (bvule i n)) -> P8\n"
EFFECT_TRY = """        void put5(const T& x) {
            if (size() == N) {
                tiny_full();
            }
            try {
                _bump();
            } catch (...) {
                throw;
            }
            _v[size() - 1] = x;
        }
""" + BUMP

# this object's size changed where the tool did not see a call through this (DESIGN 1337, fix round 6): a lambda whose
# body changes it, called later; *this given to a function; a call through a pointer to this; and a post line read
# with the size after the call's effect, where it states the size before. LAMBDA_GROWS holds on a17f112a4's tool too
# (it took the statement making the lambda for the change, the check standing before it): a control; LAMBDA_CALLED
# makes the lambda before the check and calls it after, where that tool saw no change (a lambda's call is an operator)
# this object's size through its size member, and an index into what is no slots (DESIGN 1337, fix round 7: the
# review's R6-D3 and R6-D4)
THIS_ALIAS = """        size_type cut2() {
            if (size() == 0) {
                tiny_full();
            }
            size_type& n = _size;
            n = 0;
            return size() - 1;
        }
    private:"""
THIS_ADDRESS = """        size_type cut3() {
            if (size() == 0) {
                tiny_full();
            }
            size_type* q = &_size;
            *q = 0;
            return size() - 1;
        }
    private:"""
LOCAL_ARRAY = """        T peek(size_type i) {
            T tmp[2] = {};
            if (i >= N) {
                tiny_full();
            }
            return tmp[i];
        }
    private:"""
POINTER_HELD = """        T& at2(size_type i) {
            T* q = _v;
            if (i >= N) {
                tiny_full();
            }
            return q[i];
        }
    private:"""
POINTER_WRITTEN = """        T& at3(size_type i) {
            T* q = _v;
            if (i >= N) {
                tiny_full();
            }
            q = q + 1;
            return q[i];
        }
    private:"""
# where the tool read a type's text, a declarator or a name for more than it proves (DESIGN 1337, fix round 8: the
# review's R7-D1 and R7-D2, rv_array2d, rv_array_ptr, rv_other_n and rv_same_n its probe's cases as it wrote them, and
# the list of every such place the round made)
RV_ARRAY2D = """        T cell(size_type i) {
            T m[2][3] = {};
            if (i >= 3) {
                tiny_full();
            }
            return m[i][0];
        }
    private:"""
ARRAY2D_ROW = """        T cell2(size_type i) {
            T m[2][3] = {};
            if (i >= 2) {
                tiny_full();
            }
            return m[i][0];
        }
    private:"""
RV_ARRAY_PTR = """        T row(size_type i) {
            T a[3] = {};
            T (*q)[3] = &a;
            if (i >= 3) {
                tiny_full();
            }
            return q[i][0];
        }
    private:"""
MEMBER2D = """        T col(size_type i) const {
            if (i >= N) {
                tiny_full();
            }
            return _w[i][0];
        }
    private:"""
ARRAY_REF = """        T ref4(size_type i, T (&r)[4]) const {
            if (i >= 4) {
                tiny_full();
            }
            return r[i];
        }
    private:"""
REF_LOCAL = """        T ref5(size_type i) const {
            T a[4] = {};
            T (&r)[4] = a;
            if (i >= 4) {
                tiny_full();
            }
            return r[i];
        }
    private:"""
ARRAY_REF_CAST = """        T ref8(size_type i) const {
            T a[2] = {};
            T (&r)[8] = reinterpret_cast<T (&)[8]>(a);
            if (i >= 8) {
                tiny_full();
            }
            return r[i];
        }
    private:"""
ARRAY_ALIAS = """        T al3(size_type i) const {
            using arr = T[3];
            arr x = {};
            if (i >= 3) {
                tiny_full();
            }
            return x[i];
        }
    private:"""
RV_OTHER_N = """        template<size_t M>
        T from(const tiny<T, M>& o, size_type i) {
            if (i >= o.size()) {
                tiny_full();
            }
            return _v[i];
        }
    private:"""
RV_SAME_N = """        T from2(const tiny& o, size_type i) {
            if (i >= o.size()) {
                tiny_full();
            }
            return _v[i];
        }
    private:"""
OTHER_NS_DECL = """namespace other {
    template<class T, std::size_t N> struct tiny {
        std::size_t size() const { return 100; }
    };
    template<class T, std::size_t N> using tiny_al = tiny<T, N>;
}
namespace sgcl {
"""
OTHER_NS = """        T from3(const other::tiny<T, N>& o, size_type i) {
            if (i >= o.size()) {
                tiny_full();
            }
            return _v[i];
        }
    private:"""
OTHER_NS_ALIAS = """        using oth = other::tiny<T, N>;
        T from6(const oth& o, size_type i) {
            if (i >= o.size()) {
                tiny_full();
            }
            return _v[i];
        }
    private:"""
ALIAS_TEMPLATE = """        T from7(const other::tiny_al<T, N>& o, size_type i) {
            if (i >= o.size()) {
                tiny_full();
            }
            return _v[i];
        }
    private:"""
USING_DECL = """        T from8(size_type i) {
            using other::tiny;
            const tiny<T, N> o{};
            if (i >= o.size()) {
                tiny_full();
            }
            return _v[i];
        }
    private:"""
USING_DECL_ALIAS = """        T from9(size_type i) {
            using other::tiny;
            using al = tiny<T, N>;
            const al o{};
            if (i >= o.size()) {
                tiny_full();
            }
            return _v[i];
        }
    private:"""
VECTOR_OF_CLASS = """        T from4(const std::vector<tiny<T, N>>& vs, size_type i) {
            if (i >= vs.size()) {
                tiny_full();
            }
            return _v[i];
        }
    private:"""
SAME_ALIAS = """        using self = tiny;
        T from5(const self& o, size_type i) {
            if (i >= o.size()) {
                tiny_full();
            }
            return _v[i];
        }
    private:"""
ASSERT_SPELLED = """        T at5(size_type i) {
            if (!(i < N && "in range")) {
                tiny_note("__assert");
            }
            return _v[i];
        }
    private:"""
LOCAL_SIZE_STORE = """        size_type shadow() {
            if (N == 0) {
                tiny_full();
            }
            size_type _size = 0;
            _size = N;
            return size() - 1;
        }
    private:"""
BLOCK_SIZE = """        T at6(size_type i) {
            size_type size();
            if (i >= size()) {
                tiny_full();
            }
            return _v[i];
        }
    private:"""
POS_WRAP = """        const T* skip2(const T* pos, size_type k) {
            return pos + k;
        }
    private:"""
POS_WRAP_FACTS = "pre skip2 (bvule pos s) -> P2\npre skip2 (bvule (bvadd pos k) s) -> P2\n"
POS_INTEGER = """        size_type next(size_type pos) {
            if (pos >= N) {
                tiny_full();
            }
            return pos + 1;
        }
    private:"""
NOTE_DECL = ("sgcl/core/tiny.h", "    [[noreturn]] void tiny_full();\n",
             "    [[noreturn]] void tiny_full();\n    void tiny_note(const char* what);\n")
VECTOR_INCLUDE = ("sgcl/core/tiny.h", "#include <cstddef>\n", "#include <cstddef>\n#include <vector>\n")
LAMBDA_CALLED = """        void put11(const T& x) {
            auto grow = [this]() { _bump(); };
            if (size() == N) {
                tiny_full();
            }
            grow();
            _v[size()] = x;
        }
""" + BUMP
LAMBDA_GROWS = """        void put6(const T& x) {
            if (size() == N) {
                tiny_full();
            }
            auto grow = [this]() { _bump(); };
            grow();
            _v[size()] = x;
        }
""" + BUMP
THIS_PASSED = """        void put7(const T& x) {
            if (size() == N) {
                tiny_full();
            }
            grow_other(*this);
            _v[size()] = x;
        }
""" + BUMP
THIS_POINTER = """        void put9(const T& x) {
            if (size() == N) {
                tiny_full();
            }
            tiny* p = this;
            p->_bump();
            _v[size()] = x;
        }
""" + BUMP
POST_BEFORE = """        void put8(const T& x) {
            _grow1();
            _v[size()] = x;
        }
    private:
        void _grow1() noexcept {
            if (size() == N) {
                tiny_full();
            }
            _set(size() + 1);
        }"""
# a store of this object's size ends what is known of another tiny's (it may be this one), though no code runs; a read of
# the size in the statement that changes it, after the change (the right side of = runs first)
OTHER_STORE = """        size_type rest2(tiny& o) {
            if (o.size() == 0) {
                tiny_full();
            }
            _size = 0;
            return o.size() - 1;
        }
    private:"""
SAME_STATEMENT_SIZE = """        void put10(const T& x) {
            if (size() == N) {
                tiny_full();
            }
            _v[size()] = (_bump(), x);
        }
""" + BUMP
POST_BEFORE_FACTS = "size-effect _grow1 (= {s1} (bvadd {s} (_ bv1 64))) -> P2\npost _grow1 (bvult {s} N) -> P2\n"


N_HEADER = """#pragma once
#include <cstddef>
#include <string_view>
namespace sgcl {
    class note {
    public:
        static size_t read(std::string_view t);
        static size_t lead(std::string_view t);
        static size_t skip(std::string_view t, size_t k);
    };
}
"""

N_SOURCE = """#include <sgcl/core/note.h>
#include <cstdint>
#include <vector>
namespace sgcl {
    namespace {
        constexpr size_t most = 64;

        bool letter(char c) {
            return c >= 'a' && c <= 'z';
        }
    }

    size_t note::read(std::string_view t) {
        if (t.size() > most || t.empty()) {
            return 0;
        }
        size_t at;
        if (t[0] == '#') {
            at = 1;
        } else {
            at = 0;
        }
        const size_t sp = t.find(' ');
        if (sp == std::string_view::npos) {
            return t.size() - at;
        }
        const size_t len = sp + 1;
        std::vector<int> marks(t.size());
        marks[sp] = t[sp];
        const size_t code = size_t(t[sp]) + 1;
        return uint32_t(len) + sp + code * 0;
    }

    size_t note::lead(std::string_view t) {
        if (t.empty()) {
            return 0;
        }
        size_t at;
        if (letter(t[0])) {
            if (t.size() < 4) {
                return 0;
            }
            at = 3;
        } else {
            at = 0;
        }
        return size_t(t[at]);
    }

    size_t note::skip(std::string_view t, size_t k) {
        const size_t next = k + 1;
        return next;
    }
}
"""

N_FACTS = """# the facts of note
header sgcl/core/note.h
source src/core/note.cpp
filter note
assume skip (bvult k {size:t}) -> P7
argued read: size_t(t[sp]) + 1 -> P8
"""


# three shapes the single-assignment form and the join's implications once called decided while a run reads t[50] of
# "ab" (DESIGN 1337, fix round 1): an assignment that is an arm's bare statement, one inside an initialiser, and an
# else arm writing a variable of the if's condition
SKIP_DECL = "        static size_t skip(std::string_view t, size_t k);\n"
PICK_DECL = "        static size_t pick(std::string_view t, size_t i);\n"
SKIP_END = "        return next;\n    }\n"
PICK_BARE = """
    size_t note::pick(std::string_view t, size_t i) {
        if (t.empty()) {
            return 0;
        }
        size_t x = 0;
        if (i < 100) x = i;
        return size_t(t[x]);
    }
"""
PICK_NESTED = """
    size_t note::pick(std::string_view t, size_t i) {
        if (t.empty()) {
            return 0;
        }
        size_t x = 0;
        size_t y = (x = i);
        return size_t(t[x]) + (y & 0);
    }
"""
PICK_JOIN = """
    size_t note::pick(std::string_view t, size_t i) {
        if (t.size() > 1000) {
            return 0;
        }
        size_t x = 5;
        x = i;
        if (x < 3) {
            if (i >= t.size()) {
                return 0;
            }
        } else {
            x = 0;
        }
        return size_t(t[i]);
    }
"""
PICK_SUBSTR = """
    size_t note::pick(std::string_view t, size_t i) {
        if (t.size() > 100 || i >= t.size()) {
            return 0;
        }
        const std::string_view a = t.substr(i, 1);
        const std::string_view b = t.substr(i + 2, 1);
        return a.empty() || b.empty() ? 0 : 1;
    }
"""

# the statements through which control skips a write or a check, or comes back to one, that the walk once took in
# the order of the braces, each reading t[...] past a text a run gives (DESIGN 1337, fix round 2): a write after a
# case label, a write in a try block after a call that may throw, a goto past a check, a check of one case read at
# another, a case after a return of the one before, an else arm of an if with an init statement, a do loop's body
MAY_DECL = "    void may(size_t k);\n"
PICK_SWITCH = MAY_DECL + """
    size_t note::pick(std::string_view t, size_t i) {
        if (t.empty()) {
            return 0;
        }
        size_t y = i;
        y = i;
        switch (t.size()) {
        case 1:
            may(0);
            y = 0;
            break;
        default:
            break;
        }
        return size_t(t[y]);
    }
"""
PICK_TRY = MAY_DECL + """
    size_t note::pick(std::string_view t, size_t i) {
        size_t y = i;
        y = i;
        try {
            may(i);
            y = 0;
        } catch (...) {
        }
        if (t.empty()) {
            return 0;
        }
        return size_t(t[y]);
    }
"""
PICK_GOTO = """
    size_t note::pick(std::string_view t, size_t i) {
        if (t.size() == i) {
            goto read;
        }
        if (t.size() < 6) {
            return 0;
        }
    read:
        return size_t(t[5]);
    }
"""
PICK_CASE_FACT = """
    size_t note::pick(std::string_view t, size_t i) {
        switch (i) {
        case 1:
            (void)t.size();
            if (t.size() < 6) {
                return 0;
            }
            break;
        default:
            return size_t(t[5]);
        }
        return 0;
    }
"""
PICK_CASE_AFTER_RETURN = """
    size_t note::pick(std::string_view t, size_t i) {
        switch (i) {
        case 1:
            (void)t.size();
            return 0;
        default:
            return size_t(t[5]);
        }
        return 0;
    }
"""
PICK_IF_INIT = """
    size_t note::pick(std::string_view t, size_t i) {
        if (const size_t n = t.size(); n < 6) {
            return 0;
        } else {
            return size_t(t[i]);
        }
    }
"""
PICK_DO = """
    size_t note::pick(std::string_view t, size_t i) {
        size_t r = 0;
        do {
            r += size_t(t[i]);
        } while (r < 3);
        return r;
    }
"""
# a coroutine member, whose body the compiler wraps in its own statement (DESIGN 1337, fix round 2: never read)
CO_HEADER_OLD = "namespace sgcl {\n    class note {"
CO_HEADER = """namespace sgcl {
    struct note_task {
        struct promise_type {
            note_task get_return_object() { return {}; }
            std::suspend_never initial_suspend() noexcept { return {}; }
            std::suspend_never final_suspend() noexcept { return {}; }
            void return_void() {}
            void unhandled_exception() {}
        };
    };
    class note {"""
CO_DECL = "        static note_task pick(std::string_view t, size_t i);\n"
PICK_CO = """
    note_task note::pick(std::string_view t, size_t i) {
        co_await std::suspend_never{};
        const size_t c = size_t(t[i]);
        (void)c;
        co_return;
    }
"""
# what an if's arm learned, the check `i < n` under `i < 100`, read after it where `i < 100` is known again: it holds
# only where that if ran (DESIGN 1337, fix round 3: the implication was a fact of the whole function, so it held after
# an if nested in another arm, a case, a lambda's body never called and a try block left by a throw); t = "" and i = 5
# make the difference wrap on each of those paths
ARM_HEAD = """
    size_t note::pick(std::string_view t, size_t i) {
        const size_t n = t.size();
"""
ARM_TAIL = """        if (i >= 100) {
            return 0;
        }
        return n - i;
    }
"""
ARM_CHECK = """            if (i < 100) {
                if (i >= n) {
                    return 0;
                }
            }
"""
ARM_HELD = ARM_HEAD + ARM_CHECK + ARM_TAIL
ARM_CARRIED = ARM_HEAD + """        if (i < 100) {
            if (i < 50) {
                if (i >= n) {
                    return 0;
                }
            } else {
                if (i >= n) {
                    return 0;
                }
            }
        }
""" + ARM_TAIL
ARM_NESTED = ARM_HEAD + "        if (i == 1) {\n" + ARM_CHECK + "        }\n" + ARM_TAIL
ARM_SWITCH = ARM_HEAD + "        switch (i) {\n        case 1:\n" + ARM_CHECK + """            break;
        default:
            break;
        }
""" + ARM_TAIL
ARM_LAMBDA = ARM_HEAD + "        auto check = [&]() -> size_t {\n" + ARM_CHECK + """            return 1;
        };
        (void)check;
""" + ARM_TAIL
# what a loop with an invariant leaves at its exit, here the invariant's i <= 4, holds where the loop ran (DESIGN 1337,
# fix round 4: a fact of the whole function, so n - i was called decided where the loop never ran, after an if whose
# arm holds it and after a switch whose case holds it); t = "abcde" and i = 6 make the difference wrap
LOOP_FACTS = "invariant pick (bvule i (_ bv4 64)) -> P9\n"
LOOP_HEAD = ARM_HEAD + """        if (n < 5) {
            return 0;
        }
"""
LOOP_FOUR = """            for (size_t j = 0; j < 4; ++j) {
            }
"""
LOOP_HELD = LOOP_HEAD + "        if (i < 3) {\n" + LOOP_FOUR + """            return n - i;
        }
        return 0;
    }
"""
LOOP_IN_ARM = LOOP_HEAD + "        if (i < 3) {\n" + LOOP_FOUR + """        }
        return n - i;
    }
"""
LOOP_IN_CASE = LOOP_HEAD + """        switch (i) {
        case 1:
            if (i >= 3) {
                return 0;
            }
""" + LOOP_FOUR + """            break;
        default:
            break;
        }
        return n - i;
    }
"""
# a counted loop's step reads what its body learned only where control reaches the step at the body's end: a
# `continue` comes to it past the body's check of j (DESIGN 1337, fix round 5: the step read the check all the same
# and called ++j decided, though i = SIZE_MAX and t = "" wrap it)
STEP_PLAIN = """
    size_t note::pick(std::string_view t, size_t i) {
        for (size_t j = i; j >= i; ++j) {
            if (j >= 1000) {
                return t.size();
            }
        }
        return 0;
    }
"""
STEP_CONTINUE = """
    size_t note::pick(std::string_view t, size_t i) {
        for (size_t j = i; j >= i; ++j) {
            if (t.empty()) {
                continue;
            }
            if (j >= 1000) {
                return t.size();
            }
        }
        return 0;
    }
"""
# a loop's second pass reads another object's size anew where a call of the loop changes it (DESIGN 1337, fix round
# 5: the size read before the loop was kept, so v[2] held on a pass after v.clear())
PASS_HELD = """
    size_t note::pick(std::string_view t, size_t i) {
        std::vector<int> v(5);
        for (size_t k = 0; k < i; ++k) {
            v[2] = int(t.empty());
        }
        return 0;
    }
"""
PASS_CHANGED = """
    size_t note::pick(std::string_view t, size_t i) {
        std::vector<int> v(5);
        for (size_t k = 0; k < i; ++k) {
            v[2] = int(t.empty());
            v.clear();
        }
        return 0;
    }
"""
ARM_TRY = MAY_DECL + ARM_HEAD + "        try {\n            may(i);\n" + ARM_CHECK + """        } catch (...) {
        }
""" + ARM_TAIL


def pick(body, before=""):
    """note::pick with the body given, the source's declarations `before` it"""
    return before + "\n    size_t note::pick(std::string_view t, size_t i) {\n" + body + "    }\n"


# a stored size ends at every use of the object's name the tool does not know to read it alone, in straight code and
# in every part of a loop (DESIGN 1337, fix round 6, the review's R5-D1: only a member call through the object's own
# name ended it, so v[2] held on a second pass, and v[3] after the change, though a run reads past the vector)
V5 = "        std::vector<int> v(5);\n"
DROP = "    void drop_all(std::vector<int>& w) {\n        w.clear();\n    }\n"
PASS_ALIAS = pick(V5 + """        std::vector<int>& r = v;
        for (size_t k = 0; k < i; ++k) {
            v[2] = int(t.empty());
            r.clear();
        }
        return 0;
""")
PASS_REF = pick(V5 + """        for (size_t k = 0; k < i; ++k) {
            v[2] = int(t.empty());
            drop_all(v);
        }
        return 0;
""", DROP)
PASS_ASSIGN = pick(V5 + """        for (size_t k = 0; k < i; ++k) {
            v[2] = int(t.empty());
            v = std::vector<int>();
        }
        return 0;
""")
PASS_SWAP = pick(V5 + """        std::vector<int> w;
        for (size_t k = 0; k < i; ++k) {
            v[2] = int(t.empty());
            w.swap(v);
        }
        return 0;
""")
LINE_REF = pick(V5 + """        v[2] = int(t.empty());
        drop_all(v);
        v[3] = int(t.empty());
        return 0;
""", DROP)
LINE_SWAP = pick(V5 + """        std::vector<int> w;
        v[2] = int(t.empty());
        w.swap(v);
        v[3] = int(t.empty());
        return 0;
""")
LINE_ALIAS = pick(V5 + """        std::vector<int>& r = v;
        r.clear();
        return size_t(v[2]);
""")
# the uses read alone: an index, a read-only member call, a copy by the copy constructor and by a parameter by value,
# a range-for's range, a lambda capturing the vector whose body reads it alone (called), a constant's copy
LINE_READ_ONLY = pick(V5 + """        const std::vector<int> w = v;
        (void)take_copy(v);
        int sum = 0;
        for (int x : v) {
            sum += x;
        }
        auto first = [&]() { return v.data(); };
        (void)first();
        v[2] = sum;
        return v[3] == 0 ? v.size() : w.size();
""", "    size_t take_copy(std::vector<int> w) {\n        return w.size();\n    }\n")
# a call that kept the vector's address: any later code may change it
KEPT_BY_CALL = pick(V5 + """        keep(v);
        if (v.size() < 5) {
            return 0;
        }
        v[2] = 1;
        clear_kept();
        return size_t(v[3]);
""", """    std::vector<int>* kept_at = nullptr;
    void keep(std::vector<int>& w) {
        kept_at = &w;
    }
    void clear_kept() {
        kept_at->clear();
    }
""")
# a vector the function does not own (a parameter by reference): any code that runs may change it, b may be a
REFS_DECL = "        static size_t refs(std::vector<int>& a, std::vector<int>& b);\n"
REFS_HEAD = """
    size_t note::refs(std::vector<int>& a, std::vector<int>& b) {
        if (a.size() < 5) {
            return 0;
        }
"""
REFS_OTHER = REFS_HEAD + """        b.clear();
        return size_t(a[2]);
    }
"""
REFS_HELD = REFS_HEAD + """        a[2] = 1;
        a[3] = int(b.empty());
        return 0;
    }
"""
REFS_CODE = MAY_DECL + REFS_HEAD + """        may(0);
        a[2] = 1;
        return 0;
    }
"""
# within one statement, a read after a change it makes: the index read after the clear, a condition clearing then
# reading
SAME_STATEMENT = pick(V5 + """        v[2] = (v.clear(), 1);
        return 0;
""")
COND_CHANGE = pick(V5 + """        if (v.size() == 5 && (v.clear(), true)) {
            return size_t(v[0]);
        }
        return 0;
""")
# a declaration's value read of another of the same name: a shadowing local, a sibling block's, a local shadowing the
# source's constant (each read the other's value: t[1] and t[64] called decided for a run that reads past t)
SOME = "    size_t some(size_t k);\n"
SHADOW_NESTED = pick("""        const size_t k = 1;
        if (t.size() <= k) {
            return 0;
        }
        {
            const size_t k = some(i);
            return size_t(t[k]);
        }
""", SOME)
SHADOW_SIBLING = pick("""        if (t.size() < 2) {
            return 0;
        }
        {
            const size_t n = 1;
            (void)n;
        }
        {
            const size_t n = some(i);
            return size_t(t[n]);
        }
""", SOME)
SHADOW_CONSTANT = pick("""        if (t.size() <= 64) {
            return 0;
        }
        const size_t most = some(i);
        return size_t(t[most]);
""", SOME)
# the parts of a loop the walk never read: a for's increment, a range-for's range
INC_SITE = pick("""        for (size_t j = 0; j < i; j = j + 2) {
        }
        return 0;
""")
RANGE_SITE = pick("""        for (char c : t.substr(i + 1)) {
            (void)c;
        }
        return 0;
""")
# a scalar written under another name: a reference bound to it, a call taking it by reference
WRITTEN_ALIAS = pick("""        size_t k = 5;
        k = 0;
        if (t.empty()) {
            return 0;
        }
        size_t& r = k;
        r = 100;
        return size_t(t[k]);
""")
WRITTEN_BY_CALL = pick("""        size_t k = 5;
        k = 0;
        if (t.empty()) {
            return 0;
        }
        bump_ref(k);
        return size_t(t[k]);
""", "    void bump_ref(size_t& k) {\n        k = 100;\n    }\n")
# a counted variable written in the increment besides its step: no counted variable
COUNTED_RESET = pick("""        for (size_t j = i; j < t.size(); ++j, j = 0) {
            (void)(j - i);
        }
        return 0;
""")
# find of a type that is no text: no fact of its result
FIND_OTHER = pick("""        const cells c{};
        const size_t p = c.find('x');
        if (p == std::string_view::npos) {
            return 0;
        }
        if (t.size() < 8) {
            return 0;
        }
        return size_t(t[p]);
""", """    struct cells {
        size_t size() const { return 3; }
        size_t find(char) const { return 7; }
        int operator[](size_t) const { return 0; }
    };
""")
# a result line that says more than its result: `{r} < {0}` says the argument is not zero, on every path after the call
RESULT_LEAK = pick("""        if (t.empty()) {
            const size_t r = some(i);
            (void)r;
        }
        return i - 1;
""", SOME)
# the other ends of a stored size: a case label after a case that changed the vector, a try whose block changed it, the
# end of braces whose object's destructor may change a vector by reference, a lambda's body (run later), the path after
# a loop that changed it, and the negation of an if's condition that changed it before the if
SWITCH_REF = pick(V5 + """        switch (i) {
        case 1:
            drop_all(v);
            break;
        default:
            break;
        }
        return size_t(v[2]);
""", DROP)
ARM_REF = pick(V5 + """        if (i == 1) {
            drop_all(v);
        }
        return size_t(v[2]);
""", DROP)
TRY_REF = pick(V5 + """        try {
            may(i);
            drop_all(v);
        } catch (...) {
            return 0;
        }
        return size_t(v[2]);
""", MAY_DECL + DROP)
REFS_DESTRUCTOR = """
    struct dropper {
        std::vector<int>* p;
        ~dropper() {
            p->clear();
        }
    };
""" + REFS_HEAD + """        {
            dropper d{&a};
        }
        a[2] = 1;
        return 0;
    }
"""
LAMBDA_READS = pick(V5 + """        auto f = [&]() { return size_t(v[2]); };
        v.clear();
        return f();
""")
AFTER_LOOP = pick(V5 + """        for (size_t k = 0; k < i; ++k) {
            v.clear();
            (void)v.size();
        }
        return size_t(v[2]);
""")
NEG_AFTER_CHANGE = pick(V5 + """        if (v.empty() || (v.clear(), false)) {
            return 0;
        }
        return size_t(v[0]);
""")
# a counted variable given to a call by reference in the body: written there unseen, no counted variable
COUNTED_BY_CALL = pick("""        for (size_t j = i; j < t.size(); ++j) {
            bump_ref(j);
            (void)(j - i);
        }
        return 0;
""", "    void bump_ref(size_t& k) {\n        k = 0;\n    }\n")
# a size variable outside the function's frame, which the call between its two reads may write
GLOBAL_WRITTEN = pick("""        if (t.size() <= limit) {
            return 0;
        }
        may(0);
        return size_t(t[limit]);
""", "    size_t limit = 8;\n" + MAY_DECL)
RESULT_DEFINED = pick("""        return i - some(i);
""", SOME)


# where the tool decides what a use of a name, a cast, a temporary or a call does (DESIGN 1337, fix round 7: the
# review's R6-D1 and R6-D2 and the classifications its list found answering "read-only" for a form not shown to be one)
CAST_REF = pick(V5 + """        static_cast<std::vector<int>&>(v).clear();
        return size_t(v[2]);
""")
CAST_MOVE = pick(V5 + """        std::vector<int> w(static_cast<std::vector<int>&&>(v));
        (void)w;
        return size_t(v[2]);
""")
CAST_COPY = pick(V5 + """        std::vector<int> w(static_cast<const std::vector<int>&>(v));
        (void)w;
        return size_t(v[2]);
""")
HOLDER = """
    struct holder {
        std::vector<int>* q;
    };
    struct killer {
        std::vector<int>* q;
        ~killer() {
            q->clear();
        }
    };
    struct finder {
        std::vector<int>* q;
        size_t find(int) {
            q->clear();
            return 0;
        }
    };
"""
ESCAPED = V5 + """        holder h{&v};
        if (v.size() < 5) {
            return 0;
        }
"""
TEMP_DTOR = pick(ESCAPED + """        (void)killer{h.q};
        return size_t(v[2]);
""", HOLDER)
LOCAL_DTOR = pick(ESCAPED + """        {
            killer k{h.q};
        }
        return size_t(v[2]);
""", HOLDER)
# a temporary bound to a reference lives to its braces' end, where its destructor clears the string; the string's
# size is read inside the braces by find, whose fact holds of the function (a check inside the braces would hold only
# there, and a reading before the binding would end at the binding, whose initialisation of a class runs code)
REF_TEMP = pick("""        std::string s(5, 'a');
        text_holder h{&s};
        size_t r = 0;
        {
            const text_killer& k = text_killer{h.q};
            r = s.find('a');
            (void)k.q;
        }
        if (r == std::string::npos) {
            return 0;
        }
        return size_t(s[r]);
""", """
    struct text_holder {
        std::string* q;
    };
    struct text_killer {
        std::string* q;
        ~text_killer() {
            q->clear();
        }
    };
""")
FIND_RUNS = pick(V5 + """        holder h{&v};
        finder f{h.q};
        if (v.size() < 5) {
            return 0;
        }
        (void)f.find(1);
        return size_t(v[2]);
""", HOLDER)
COMMA = pick(V5 + """        (void(i), v).clear();
        return size_t(v[2]);
""")
MEMBER_POINTER = pick(V5 + """        auto f = &std::vector<int>::clear;
        (v.*f)();
        return size_t(v[2]);
""")
CONST_MUTABLE = pick("""        const bag b{std::vector<int>(5)};
        if (b.size() < 5) {
            return 0;
        }
        b.drop();
        return size_t(b[2]);
""", """
    struct bag {
        mutable std::vector<int> v;
        size_t size() const {
            return v.size();
        }
        int operator[](size_t k) const {
            return v.at(k);
        }
        void drop() const {
            v.clear();
        }
    };
""")
REF_TYPEDEF = pick(V5 + """        ints_ref r = v;
        r.clear();
        return size_t(v[2]);
""", """
    using ints_ref = std::vector<int>&;
""")


# where the tool read a type's or a name's text for more than it proves (DESIGN 1337, fix round 8): a size type by its
# alias's name, a view, a text type, npos and an indexable container by their names without their namespace, a
# narrowing conversion by its spelling, constants and globals by their names alone, another object's size kept across
# calls of a program's size()
ALIAS_SIGNED = pick("""        using size_type = int;
        const size_type j = i;
        if (j >= 5) {
            return 0;
        }
        if (t.size() < 5) {
            return 0;
        }
        return size_t(t[j]);
""")
VIEW_PROGRAM = pick(V5 + """        holder h{&v};
        if (v.size() < 5) {
            return 0;
        }
        app::span<int> s(h.q);
        (void)s;
        return size_t(v[2]);
""", HOLDER + """    namespace app {
        template<class X> struct span {
            X* p;
            span(std::vector<int>* q) : p(nullptr) {
                q->clear();
            }
        };
    }
""")
FIND_PROGRAM = pick("""        app::string_view w;
        const size_t r = w.find('a');
        if (r == std::string_view::npos) {
            return 0;
        }
        if (w.size() > t.size()) {
            return 0;
        }
        return size_t(t[r]);
""", """    namespace app {
        struct string_view {
            size_t size() const { return 3; }
            size_t find(char) const { return 9; }
        };
    }
""")
NPOS_PROGRAM = pick("""        const size_t r = t.find('a');
        if (r == app::marks::npos) {
            return 0;
        }
        return size_t(t[r]);
""", """    namespace app {
        struct marks {
            static constexpr size_t npos = 5;
        };
    }
""")
FIND_EMPTY = pick("""        const size_t r = t.rfind("");
        if (r == std::string_view::npos) {
            return 0;
        }
        return size_t(t[r]);
""")
INDEX_PROGRAM = pick("""        app::ring g{};
        if (g.size() < 5) {
            return 0;
        }
        return size_t(g[4]);
""", """    namespace app {
        struct ring {
            size_t size() const { return 100; }
            int operator[](size_t k) const { return d[k]; }
            int d[3];
        };
    }
""")
NARROW_ALIAS = pick("""        using u32 = uint32_t;
        return size_t(u32(i));
""")
TWO_CONSTANTS = pick("""        if (t.size() < lb::lim) {
            return 0;
        }
        if (i >= la::lim) {
            return 0;
        }
        return size_t(t[i]);
""", """    namespace la {
        constexpr size_t lim = 100;
    }
    namespace lb {
        constexpr size_t lim = 2;
    }
""")
TWO_GLOBALS = pick("""        size_t r = 0;
        {
            using ga::s;
            r = s.find('a');
        }
        if (r == std::string::npos) {
            return 0;
        }
        {
            using gb::s;
            return size_t(s[r]);
        }
""", """    namespace ga {
        std::string s = "abc";
    }
    namespace gb {
        std::string s;
    }
""")
MEMBER_CONSTANT = pick("""        if (t.size() < least) {
            return 0;
        }
        return size_t(t[40]);
""")
SIZE_PROGRAM = pick("""        const app::counter c{};
        if (t.size() <= c.size()) {
            return 0;
        }
        return size_t(t[c.size()]);
""", """    namespace app {
        struct counter {
            mutable size_t k = 0;
            size_t size() const {
                return ++k;
            }
        };
    }
""")


def write_source_tree(root):
    for rel, text in (("sgcl/core/note.h", N_HEADER), ("src/core/note.cpp", N_SOURCE), ("tests/note.sizes", N_FACTS)):
        p = os.path.join(root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)


# a local declared in two sibling blocks, an index by it in each (DESIGN 1574: an assume line over it holds of each
# declaration only in the form that says so, `each <count>`)
EACH_DECL = "        static size_t twice(std::string_view t, size_t i, bool b);\n"
EACH_BODY = """
    size_t note::twice(std::string_view t, size_t i, bool b) {
        if (b) {
            const size_t k = i / 3;
            return size_t(t[k]);
        } else {
            const size_t k = i / 2;
            return size_t(t[k + 1]);
        }
    }
"""
EACH_TREE = [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + EACH_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + EACH_BODY)]
EACH_FACT = "assume twice each 2 (and (bvult k {size:t}) (bvult (bvadd k (_ bv1 64)) {size:t})) -> P7\n"

# a function whose locals a and b an if on a condition the tool does not translate writes (DESIGN 1574)
TIE_DECL = "        static size_t tie(std::string_view t);\n"


def tie_body(middle):
    return """
    size_t note::tie(std::string_view t) {
        if (t.size() < 4) {
            return 0;
        }
        size_t a = 0;
        size_t b = 0;
%s
        return size_t(t[b - a]);
    }
""" % middle


def tie_tree(middle):
    return [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + TIE_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + tie_body(middle))]


TIE = """        if (letter(t[0])) {
            a = 1;
            b = 3;
        }"""
TIE_BROKEN = """        if (letter(t[0])) {
            a = 1;
            b = 0;
        }"""
TIE_ELSE = """        if (letter(t[0])) {
            a = 1;
            b = 3;
        } else {
            a = 2;
            b = 2;
        }"""
TIE_ELSE_BROKEN = TIE_ELSE.replace("a = 2;", "a = 3;")
TIE_LEAVES = """        if (letter(t[0])) {
            a = 1;
            b = 3;
        } else {
            return 0;
        }"""
TIE_SIBLING = """        if (letter(t[0])) {
            a = 1;
        }
        if (letter(t[1])) {
            b = 3;
        }"""
TIE_NESTED = """        if (letter(t[0])) {
            a = 1;
            if (letter(t[1])) {
                b = 3;
            }
        }"""
TIE_LOOP = """        b = 2;
        for (size_t i = 0; i < 2; ++i) {
            if (letter(t[i])) {
                a = 1;
            } else {
                b = 0;
            }
        }"""

# an assume fact over a local and the values it is given (DESIGN 1574)
PIN_DECL = "        static size_t pin(std::string_view t, size_t i);\n"
PIN_FACT = "assume pin (bvule k (_ bv10 64)) -> P7\n"


def pin_tree(middle, fact=True):
    body = """
    size_t note::pin(std::string_view t, size_t i) {
        if (t.size() < 12) {
            return 0;
        }
%s
        return size_t(t[k]);
    }
""" % middle
    return ([("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PIN_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + body)]
            + ([("tests/note.sizes", None, PIN_FACT)] if fact else []))


PIN_ARM = """        size_t k = size_t(t[0]);
        if (i < 3) {
            k = i;
        } else {
            k = 1;
        }"""

# a const member function reading a table of declared extent at a signed member, bounded by the conjuncts of the if
# around each read and by an if before that returns (DESIGN 1574: such an index was left untranslated, so a guard
# moved past the table's end, `_scale <= 19`, was refused by no part)
TABLE_DECL = """        size_t ten() const;
    private:
        int _scale = 0;
        bool _on = false;
"""
TABLE_HEAD = """namespace sgcl {
    namespace detail {
        inline constexpr long long Ten[19] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 100000000,
                                              1000000000, 10000000000, 100000000000, 1000000000000, 10000000000000,
                                              100000000000000, 1000000000000000, 10000000000000000,
                                              100000000000000000, 1000000000000000000};
    }
    class note {"""
TABLE_BODY = """
    size_t note::ten() const {
        if (_scale <= 0) {
            if (_scale < -18) {
                return 0;
            }
            return size_t(detail::Ten[-_scale]);
        }
        if (_on && _scale <= 18) {
            return size_t(detail::Ten[_scale]);
        }
        return 0;
    }
"""


def table_tree(body=TABLE_BODY):
    return [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + TABLE_DECL),
            ("sgcl/core/note.h", "namespace sgcl {\n    class note {", TABLE_HEAD),
            ("src/core/note.cpp", SKIP_END, SKIP_END + body)]


# the signed table index read where its value may change between the comparison that bounds it and the read (the
# reviews of package 1574, fix rounds 1 to 3: each read held, though a run reads Ten[40]). A member of this is one
# value only where the body writes nothing but its own locals held by value; each body below may write something
# else, each an S2 with the fixed tool (the read untranslated). Rounds 1 and 2: a non-const reference to the class
# (ten_alias), const_cast (ten_cast), a const pointer to a non-const object (ten_constptr, `note* const`), a pointer to
# a pointer (ten_ptrptr), a non-const global of the class (ten_global), a global pointer (ten_globalptr), the class's
# own member pointing to the class (ten_member), a span of the class (ten_span: an element written; ten_spancall: the
# span handed to a call), a call returning a reference (ten_getter), a global of a class derived from the class
# calling its own member (ten_derived), a pointer to a base of the class whose virtual function the class overrides
# (ten_base), a reference to an int (ten_intref), a pointer to unsigned char (ten_bytes), a mutable member a const
# member function writes (ten_mutable); and an int local an if's arm assigns (ten_join) or one assigned
# unconditionally (ten_direct, an S1 before round 1). Round 3, the constructs of clang's dump through which a body
# names a writable object, each its case: a member function template with its explicit instantiation (ten_tmpl, the
# re-review's D9), an abbreviated template (ten_abbr), a generic lambda (ten_generic), a global of a class holding the
# class by value, assigned (ten_wrap, D9), a by-value parameter of a class holding a pointer, used only through its
# member function (ten_holdcall), such a local from a call (ten_holdlocal), such a temporary (ten_holdtemp), a local
# holding it one level deeper (ten_deep), a lambda capturing a local by reference (ten_lambdaref: no write of the
# object, the reading's own strictness) and one capturing a global by reference (ten_lambdainit), a C cast
# (ten_ccast), a cast through an integer (ten_intcast), inline assembly (ten_asm), a co_await between the check and
# the read (ten_coro), a default argument naming a global (ten_default), a default member initialiser taking a
# global's address (ten_grab), a range-for's hidden reference (ten_rangefor), a structured binding by reference
# (ten_binding), a pair holding a pointer given to a call (ten_pair), a static local pointer (ten_static), a static
# member (ten_staticmember), a local reference (ten_localref), a call returning a pointer (ten_getptr), a pointer to
# member applied to a global (ten_mptr), a catch by reference (ten_catch: the exception object, no write of the
# object) and a global of another type written (ten_otherglobal: no relation of classes asked). Held: a const
# reference (ten_constref) and a span of const objects (ten_constspan) of the class, by-value locals the body writes
# (ten_local: an int, an array decayed into a call, a struct of ints), and the page's one limit, what a function the
# body calls does inside: a call that names no object (ten_hidden: decided, though probe_global.ten_hidden() reads
# Ten[40]) and a call of a const member function of this (ten_selfcall)
GUARD = """        if (_scale < 0) {
            return 0;
        }
        if (_scale > 18) {
            return 0;
        }
"""
JGUARD = GUARD.replace("_scale", "j")
MGUARD = GUARD.replace("_scale", "_m")
WRITE_HEAD = TABLE_HEAD.replace("    class note {", """    struct poke_base {
        virtual void poke(int value) = 0;
    };
    struct holder;
    struct probe_task {
        struct promise_type {
            probe_task get_return_object() {
                return {};
            }
            std::suspend_never initial_suspend() noexcept {
                return {};
            }
            std::suspend_never final_suspend() noexcept {
                return {};
            }
            void return_void() {
            }
            void unhandled_exception() {
            }
        };
    };
    class note : public poke_base {""")
WRITE_DECL = """        size_t ten() const;
        size_t ten_alias(note& other) const;
        size_t ten_cast() const;
        size_t ten_join(bool flag) const;
        size_t ten_direct() const;
        size_t ten_constref(const note& other) const;
        void set(int value);
        void poke(int value) override;
        void bump() const;
        size_t ten_constptr(note* const other) const;
        size_t ten_ptrptr(note** other) const;
        size_t ten_global() const;
        size_t ten_globalptr() const;
        size_t ten_member() const;
        size_t ten_span(std::span<note> items) const;
        size_t ten_spancall(std::span<note> items) const;
        size_t ten_constspan(std::span<const note> items) const;
        size_t ten_getter() const;
        size_t ten_derived() const;
        size_t ten_base(poke_base* b) const;
        size_t ten_intref(int& r) const;
        size_t ten_bytes(unsigned char* b) const;
        size_t ten_mutable() const;
        size_t ten_hidden() const;
        template<class T> size_t ten_tmpl(T& other) const;
        size_t ten_abbr(auto& other) const;
        size_t ten_generic() const;
        size_t ten_wrap() const;
        size_t ten_holdcall(holder h) const;
        size_t ten_holdlocal() const;
        size_t ten_holdtemp() const;
        size_t ten_deep() const;
        size_t ten_lambdaref() const;
        size_t ten_lambdainit() const;
        size_t ten_ccast() const;
        size_t ten_intcast() const;
        size_t ten_asm() const;
        probe_task ten_coro() const;
        size_t ten_default() const;
        size_t ten_grab() const;
        size_t ten_rangefor() const;
        size_t ten_binding() const;
        size_t ten_pair() const;
        size_t ten_static() const;
        size_t ten_staticmember() const;
        size_t ten_localref() const;
        size_t ten_getptr() const;
        size_t ten_mptr() const;
        size_t ten_catch() const;
        size_t ten_otherglobal() const;
        size_t ten_local() const;
        size_t ten_selfcall() const;
        static note shared;
    private:
        int _scale = 0;
        bool _on = false;
        note* _next = nullptr;
        mutable int _m = 0;
"""
WRITE_BODY = """
    note probe_global;
    note* probe_ptr = &probe_global;
    note note::shared;
    note probe_array[2];
    int probe_int = 0;

    struct probe_child : note {
        void poke2() {
            set(40);
        }
    };
    probe_child probe_child_global;

    note& probe_get() {
        return probe_global;
    }

    note* probe_ptr_get() {
        return &probe_global;
    }

    void probe_all(std::span<note> items) {
        items.data()->set(40);
    }

    void probe_hidden() {
        probe_global.set(40);
    }

    struct wrap {
        note n;
        explicit wrap(int value) {
            n.set(value);
        }
    };
    wrap probe_wrap(0);

    struct holder {
        note* p;
        void poke() const;
    };

    struct deep {
        holder h;
        int k;
    };

    struct probe_plain {
        int a;
        int b;
    };

    holder probe_holder() {
        return holder{&probe_global};
    }

    void probe_fill(int* b) {
        b[0] = 1;
    }

    void probe_default(note& n = probe_global) {
        n.set(40);
    }

    struct probe_grab {
        note* p = &probe_global;
        void poke() const {
            p->set(40);
        }
    };

    std::pair<note*, int> probe_pair() {
        return {&probe_global, 0};
    }

    void probe_use(std::pair<note*, int> p) {
        p.first->set(40);
    }

    std::span<note> probe_items() {
        return std::span<note>(probe_array);
    }

    size_t note::ten() const {
        return 0;
    }

    void note::set(int value) {
        _scale = value;
    }

    void note::poke(int value) {
        _scale = value;
    }

    void note::bump() const {
        _m = 40;
    }

    void holder::poke() const {
        p->set(40);
    }

    size_t note::ten_alias(note& other) const {
%(g)s        other._scale = 40;
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_cast() const {
%(g)s        const_cast<note*>(this)->_scale = 40;
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_join(bool flag) const {
        int j = _scale;
%(j)s        if (flag) {
            j = 40;
        }
        return size_t(detail::Ten[j]);
    }

    size_t note::ten_direct() const {
        int j = _scale;
%(j)s        j = 40;
        return size_t(detail::Ten[j]);
    }

    size_t note::ten_constref(const note& other) const {
        if (other._on) {
            return 1;
        }
%(g)s        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_constptr(note* const other) const {
%(g)s        other->set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_ptrptr(note** other) const {
%(g)s        (*other)->set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_global() const {
%(g)s        probe_global.set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_globalptr() const {
%(g)s        probe_ptr->set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_member() const {
%(g)s        _next->set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_span(std::span<note> items) const {
%(g)s        items.data()->set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_spancall(std::span<note> items) const {
%(g)s        probe_all(items);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_constspan(std::span<const note> items) const {
        if (items.empty()) {
            return 1;
        }
%(g)s        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_getter() const {
%(g)s        probe_get().set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_derived() const {
%(g)s        probe_child_global.poke2();
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_base(poke_base* b) const {
%(g)s        b->poke(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_intref(int& r) const {
%(g)s        r = 40;
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_bytes(unsigned char* b) const {
%(g)s        *b = 40;
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_mutable() const {
%(m)s        bump();
        return size_t(detail::Ten[_m]);
    }

    size_t note::ten_hidden() const {
%(g)s        probe_hidden();
        return size_t(detail::Ten[_scale]);
    }

    template<class T>
    size_t note::ten_tmpl(T& other) const {
%(g)s        other.set(40);
        return size_t(detail::Ten[_scale]);
    }

    template size_t note::ten_tmpl<note>(note& other) const;

    size_t note::ten_abbr(auto& other) const {
%(g)s        other.set(40);
        return size_t(detail::Ten[_scale]);
    }

    template size_t note::ten_abbr(note& other) const;

    size_t note::ten_generic() const {
%(g)s        auto f = [](auto& o) {
            o.set(40);
        };
        f(probe_global);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_wrap() const {
%(g)s        probe_wrap = wrap(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_holdcall(holder h) const {
%(g)s        h.poke();
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_holdlocal() const {
%(g)s        holder h = probe_holder();
        h.poke();
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_holdtemp() const {
%(g)s        probe_holder().poke();
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_deep() const {
%(g)s        deep d{probe_holder(), 0};
        d.h.poke();
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_lambdaref() const {
%(g)s        int k = 0;
        auto f = [&k] {
            k = 1;
        };
        f();
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_lambdainit() const {
%(g)s        auto f = [&n = probe_global] {
            n.set(40);
        };
        f();
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_ccast() const {
%(g)s        ((note*)this)->set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_intcast() const {
%(g)s        reinterpret_cast<note*>(reinterpret_cast<uintptr_t>(this))->set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_asm() const {
%(g)s        asm volatile("" ::: "memory");
        return size_t(detail::Ten[_scale]);
    }

    probe_task note::ten_coro() const {
        if (_scale >= 0 && _scale <= 18) {
            co_await std::suspend_always{};
            (void)size_t(detail::Ten[_scale]);
        }
    }

    size_t note::ten_default() const {
%(g)s        probe_default();
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_grab() const {
%(g)s        probe_grab{}.poke();
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_rangefor() const {
%(g)s        for (note& n : probe_items()) {
            n.set(40);
        }
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_binding() const {
%(g)s        auto& [n] = probe_wrap;
        n.set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_pair() const {
%(g)s        std::pair<note*, int> p = probe_pair();
        probe_use(p);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_static() const {
%(g)s        static note* keep = &probe_global;
        keep->set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_staticmember() const {
%(g)s        shared.set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_localref() const {
%(g)s        note& r = probe_get();
        r.set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_getptr() const {
%(g)s        probe_ptr_get()->set(40);
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_mptr() const {
%(g)s        int note::* m = &note::_scale;
        probe_global.*m = 40;
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_catch() const {
        try {
            throw 40;
        } catch (int& e) {
            e = 1;
        }
%(g)s        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_otherglobal() const {
%(g)s        probe_int = 40;
        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_local() const {
        int k = 1;
        k = 2;
        int buf[4] = {};
        buf[1] = k;
        probe_fill(buf);
        probe_plain pp{1, 2};
        pp.a = buf[2];
%(g)s        return size_t(detail::Ten[_scale]);
    }

    size_t note::ten_selfcall() const {
%(g)s        (void)ten();
        return size_t(detail::Ten[_scale]);
    }
""" % {"g": GUARD, "j": JGUARD, "m": MGUARD}
WRITE_FOUND = [("S2", "ten_%s: detail::Ten[_scale]" % f) for f in
               ("alias", "cast", "constptr", "ptrptr", "global", "globalptr", "member", "span", "spancall", "getter",
                "derived", "base", "intref", "bytes", "tmpl", "abbr", "generic", "wrap", "holdcall", "holdlocal",
                "holdtemp", "deep", "lambdaref", "lambdainit", "ccast", "intcast", "asm", "coro", "default", "grab",
                "rangefor", "binding", "pair", "static", "staticmember", "localref", "getptr", "mptr", "catch",
                "otherglobal")] + \
    [("S2", "ten_join: detail::Ten[j]"), ("S2", "ten_direct: detail::Ten[j]"), ("S2", "ten_mutable: detail::Ten[_m]")]


def write_tree(body=WRITE_BODY):
    return [("sgcl/core/note.h", "#include <string_view>\n", "#include <coroutine>\n#include <span>\n#include <string_view>\n"),
            ("src/core/note.cpp", "#include <vector>\n", "#include <utility>\n#include <vector>\n"),
            ("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + WRITE_DECL),
            ("sgcl/core/note.h", "namespace sgcl {\n    class note {", WRITE_HEAD),
            ("src/core/note.cpp", SKIP_END, SKIP_END + body)]


# the refusal's text a case wants, beside its status
REFUSED_TEXT = {
    "src_each_plain": "an assume line that holds of each declaration says so: `assume <function> each 2 <smt>`",
    "src_each_count": "says each 3 and names k, of which the function declares 2",
}

SOURCE_CASES = [
    ("src_each_none", EACH_TREE, [], 1, [("S1", "twice: t[k]"), ("S1", "twice: t[k + 1]"), ("S1", "twice: k + 1")]),
    ("src_each", EACH_TREE + [("tests/note.sizes", None, EACH_FACT)], [], 0, []),
    ("src_each_short", EACH_TREE + [("tests/note.sizes", None, "assume twice each 2 (bvult k {size:t}) -> P7\n")], [], 1,
     [("S1", "twice: t[k + 1]")]),
    ("src_each_plain", EACH_TREE + [("tests/note.sizes", None, "assume twice (bvult k {size:t}) -> P7\n")], [], 2, []),
    ("src_pin_none", pin_tree("        const size_t k = i;", False), [], 1, [("S1", "pin: t[k]")]),
    ("src_pin", pin_tree("        const size_t k = i;"), [], 0, []),
    ("src_pin_false", pin_tree("        const size_t k = 20;"), [], 1,
     [("S8", "pin: assume pin at the declaration of k"), ("S5", "pin: t[k]")]),
    ("src_pin_redundant", pin_tree("        const size_t k = 5;"), [], 0, []),
    ("src_pin_assign", pin_tree("        size_t k = 0;\n        k = i;"), [], 0, []),
    ("src_pin_assign_false", pin_tree("        size_t k = 0;\n        k = 20;"), [], 1,
     [("S8", "pin: assume pin at the assignment of k"), ("S5", "pin: t[k]")]),
    ("src_pin_arm", pin_tree(PIN_ARM), [], 0, []),
    ("src_tie", tie_tree(TIE), [], 0, []),
    ("src_tie_broken", tie_tree(TIE_BROKEN), [], 1, [("S1", "tie: t[b - a]"), ("S1", "tie: b - a")]),
    ("src_tie_else", tie_tree(TIE_ELSE), [], 0, []),
    ("src_tie_else_broken", tie_tree(TIE_ELSE_BROKEN), [], 1, [("S1", "tie: t[b - a]"), ("S1", "tie: b - a")]),
    ("src_tie_leaves", tie_tree(TIE_LEAVES), [], 0, []),
    ("src_tie_sibling", tie_tree(TIE_SIBLING), [], 1, [("S1", "tie: t[b - a]"), ("S1", "tie: b - a")]),
    ("src_tie_nested", tie_tree(TIE_NESTED), [], 1, [("S1", "tie: t[b - a]"), ("S1", "tie: b - a")]),
    ("src_tie_loop", tie_tree(TIE_LOOP), [], 1, [("S2", "tie: t[b - a]"), ("S2", "tie: b - a")]),
    ("src_each_count", EACH_TREE + [("tests/note.sizes", None, "assume twice each 3 (bvult k {size:t}) -> P7\n")], [], 2, []),
    ("src_table", table_tree(), [], 0, []),
    ("src_table_past", table_tree(TABLE_BODY.replace("_on && _scale <= 18", "_on && _scale <= 19")), [], 1,
     [("S1", "ten: detail::Ten[_scale]")]),
    ("src_table_low", table_tree(TABLE_BODY.replace("_scale < -18", "_scale < -19")), [], 1,
     [("S1", "ten: detail::Ten[-_scale]")]),
    ("src_table_open", table_tree(TABLE_BODY.replace("return size_t(detail::Ten[-_scale]);", "(void)detail::Ten[-_scale];")),
     [], 1, [("S1", "ten: detail::Ten[_scale]")]),
    ("src_table_write", write_tree(), [], 1, WRITE_FOUND),
    ("src_clean", [], [], 0, []),
    ("src_or_off", [("src/core/note.cpp", "if (t.size() > most || t.empty()) {", "if (t.size() > most) {")], [], 1,
     [("S1", "t[0]"), ("S1", "t.size() - at")]),
    ("src_npos_off", [("src/core/note.cpp", "if (sp == std::string_view::npos) {", "if (sp == 0) {")], [], 1,
     [("S1", "sp + 1"), ("S1", "marks[sp]"), ("S1", "t[sp]"), ("S1", "t[sp]")]),
    ("src_join_off", [("src/core/note.cpp", "            at = 0;\n        }\n        const size_t sp", "            at = 2;\n        }\n        const size_t sp")],
     [], 1, [("S1", "t.size() - at")]),
    ("src_vector_off", [("src/core/note.cpp", "std::vector<int> marks(t.size());", "std::vector<int> marks(sp);")], [], 1,
     [("S1", "marks[sp]")]),
    ("src_narrow", [("src/core/note.cpp", "constexpr size_t most = 64;", "constexpr size_t most = size_t(1) << 40;")], [], 1,
     [("S1", "uint32_t(len)")]),
    ("src_widening", [("src/core/note.cpp", "        return size_t(t[at]);", "        const int d = 2;\n        (void)int32_t(d);\n        return size_t(t[at]);")],
     [], 0, []),
    ("src_branch_off", [("src/core/note.cpp", "            if (t.size() < 4) {\n                return 0;\n            }\n", "")], [], 1,
     [("S1", "t[at]")]),
    ("src_unassumed", [("tests/note.sizes", "assume skip (bvult k {size:t}) -> P7\n", "")], [], 1, [("S1", "k + 1")]),
    ("src_unnamed", [("tests/note.sizes", "source src/core/note.cpp\n", "")], [], 1, [("S3", "read: size_t(t[sp]) + 1")]),
    ("src_bare_arm", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PICK_BARE)],
     [], 1, [("S2", "pick: t[x]: not translated: x")]),
    ("src_in_expression", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PICK_NESTED)],
     [], 1, [("S2", "pick: t[x]: not translated: x"), ("S2", "pick: size_t(t[x]) + (y & 0)")]),
    ("src_else_writes_condition", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PICK_JOIN)],
     [], 1, [("S1", "t[i]")]),
    ("src_substr", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PICK_SUBSTR)],
     [], 1, [("S1", "t.substr(i + 2, 1)")]),
    ("src_switch_write", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PICK_SWITCH)],
     [], 1, [("S2", "pick: t[y]: not translated: y")]),
    ("src_try_write", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PICK_TRY)],
     [], 1, [("S2", "pick: t[y]: not translated: y")]),
    ("src_goto", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PICK_GOTO)],
     [], 1, [("S2", "pick: t[5]: not translated: a goto or a label")]),
    ("src_case_fact", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PICK_CASE_FACT)],
     [], 1, [("S1", "pick: t[5]")]),
    ("src_case_after_return", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL),
                               ("src/core/note.cpp", SKIP_END, SKIP_END + PICK_CASE_AFTER_RETURN)],
     [], 1, [("S1", "pick: t[5]")]),
    ("src_if_init", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PICK_IF_INIT)],
     [], 1, [("S1", "pick: t[i]")]),
    ("src_coroutine", [("sgcl/core/note.h", "#include <string_view>\n", "#include <string_view>\n#include <coroutine>\n"),
                       ("sgcl/core/note.h", CO_HEADER_OLD, CO_HEADER), ("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + CO_DECL),
                       ("src/core/note.cpp", SKIP_END, SKIP_END + PICK_CO)],
     [], 1, [("S1", "pick: t[i]")]),
    ("src_do_body", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PICK_DO)],
     [], 1, [("S1", "pick: t[i]")]),
    ("src_arm_held", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + ARM_HELD)],
     [], 0, []),
    ("src_arm_carried", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + ARM_CARRIED)],
     [], 0, []),
    ("src_arm_nested", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + ARM_NESTED)],
     [], 1, [("S1", "pick: n - i")]),
    ("src_arm_switch", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + ARM_SWITCH)],
     [], 1, [("S1", "pick: n - i")]),
    ("src_arm_lambda", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + ARM_LAMBDA)],
     [], 1, [("S1", "pick: n - i")]),
    ("src_arm_try", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + ARM_TRY)],
     [], 1, [("S1", "pick: n - i")]),
    ("src_step_plain", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + STEP_PLAIN)],
     [], 0, []),
    ("src_step_continue", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + STEP_CONTINUE)],
     [], 1, [("S1", "pick: ++j")]),
    ("src_pass_held", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PASS_HELD)],
     [], 0, []),
    ("src_pass_changed", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PASS_CHANGED)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_loop_held", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + LOOP_HELD),
                       ("tests/note.sizes", None, LOOP_FACTS)], [], 0, []),
    ("src_loop_in_arm", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + LOOP_IN_ARM),
                         ("tests/note.sizes", None, LOOP_FACTS)], [], 1, [("S1", "pick: n - i")]),
    ("src_loop_in_case", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + LOOP_IN_CASE),
                          ("tests/note.sizes", None, LOOP_FACTS)], [], 1, [("S1", "pick: n - i")]),
    ("src_pass_alias", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PASS_ALIAS)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_pass_ref", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PASS_REF)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_pass_assign", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PASS_ASSIGN)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_pass_swap", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + PASS_SWAP)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_line_ref", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + LINE_REF)],
     [], 1, [("S1", "pick: v[3]")]),
    ("src_line_swap", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + LINE_SWAP)],
     [], 1, [("S1", "pick: v[3]")]),
    ("src_line_alias", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + LINE_ALIAS)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_line_read_only", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + LINE_READ_ONLY)],
     [], 0, []),
    ("src_kept_by_call", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + KEPT_BY_CALL)],
     [], 1, [("S1", "pick: v[3]")]),
    ("src_refs_other", [("sgcl/core/note.h", "#include <string_view>\n", "#include <string_view>\n#include <vector>\n"), ("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + REFS_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + REFS_OTHER)],
     [], 1, [("S1", "refs: a[2]")]),
    ("src_refs_held", [("sgcl/core/note.h", "#include <string_view>\n", "#include <string_view>\n#include <vector>\n"), ("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + REFS_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + REFS_HELD)],
     [], 0, []),
    ("src_refs_code", [("sgcl/core/note.h", "#include <string_view>\n", "#include <string_view>\n#include <vector>\n"), ("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + REFS_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + REFS_CODE)],
     [], 1, [("S1", "refs: a[2]")]),
    ("src_refs_keeps", [("sgcl/core/note.h", "#include <string_view>\n", "#include <string_view>\n#include <vector>\n"), ("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + REFS_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + REFS_CODE), ("tests/note.sizes", None, "keeps may -> P7\n")],
     [], 0, []),
    ("src_same_statement", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + SAME_STATEMENT)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_cond_change", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + COND_CHANGE)],
     [], 1, [("S1", "pick: v[0]")]),
    ("src_shadow_nested", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + SHADOW_NESTED)],
     [], 1, [("S1", "pick: t[k]")]),
    ("src_shadow_sibling", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + SHADOW_SIBLING)],
     [], 1, [("S1", "pick: t[n]")]),
    ("src_shadow_constant", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + SHADOW_CONSTANT)],
     [], 1, [("S1", "pick: t[most]")]),
    ("src_inc_site", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + INC_SITE)],
     [], 1, [("S1", "pick: j + 2")]),
    ("src_range_site", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + RANGE_SITE)],
     [], 1, [("S1", "pick: t.substr(i + 1)"), ("S1", "pick: i + 1")]),
    ("src_written_alias", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + WRITTEN_ALIAS)],
     [], 1, [("S2", "pick: t[k]: not translated: k")]),
    ("src_written_by_call", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + WRITTEN_BY_CALL)],
     [], 1, [("S2", "pick: t[k]: not translated: k")]),
    ("src_counted_reset", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + COUNTED_RESET)],
     [], 1, [("S1", "pick: j - i")]),
    ("src_find_other", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + FIND_OTHER)],
     [], 1, [("S1", "pick: t[p]")]),
    ("src_switch_ref", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + SWITCH_REF)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_arm_ref", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + ARM_REF)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_try_ref", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + TRY_REF)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_refs_destructor", [("sgcl/core/note.h", "#include <string_view>\n", "#include <string_view>\n#include <vector>\n"), ("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + REFS_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + REFS_DESTRUCTOR)],
     [], 1, [("S1", "refs: a[2]")]),
    ("src_lambda_reads", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + LAMBDA_READS)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_after_loop", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + AFTER_LOOP)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_neg_after_change", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + NEG_AFTER_CHANGE)],
     [], 1, [("S1", "pick: v[0]")]),
    ("src_counted_by_call", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + COUNTED_BY_CALL)],
     [], 1, [("S2", "pick: j - i: not translated: j")]),
    ("src_global_written", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + GLOBAL_WRITTEN)],
     [], 1, [("S2", "pick: t[limit]: not translated: limit")]),
    ("src_result_leak", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + RESULT_LEAK),
                     ("tests/note.sizes", None, "result some (bvult {r} {0}) -> P7\n")],
     [], 1, [("S7", "result line of some"), ("S1", "pick: i - 1")]),
    ("src_result_defined", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + RESULT_DEFINED),
                     ("tests/note.sizes", None, "result some (bvule {r} {0}) -> P7\n")],
     [], 0, []),
    ("src_cast_ref", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + CAST_REF)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_cast_move", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + CAST_MOVE)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_cast_copy", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + CAST_COPY)],
     [], 0, []),
    ("src_temp_dtor", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + TEMP_DTOR)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_local_dtor", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + LOCAL_DTOR)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_ref_temp", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", "#include <vector>\n", "#include <vector>\n#include <string>\n"),
                      ("src/core/note.cpp", SKIP_END, SKIP_END + REF_TEMP)],
     [], 1, [("S1", "pick: s[r]")]),
    ("src_find_runs", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + FIND_RUNS)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_comma", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + COMMA)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_member_pointer", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + MEMBER_POINTER)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_const_mutable", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + CONST_MUTABLE)],
     [], 1, [("S2", "pick: b[2]")]),
    ("src_ref_typedef", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + REF_TYPEDEF)],
     [], 1, [("S1", "pick: v[2]")]),
    ("src_alias_signed", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + ALIAS_SIGNED)], [], 1, [("S2", "pick: t[j]")]),
    ("src_view_program", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + VIEW_PROGRAM)], [], 1, [("S1", "pick: v[2]")]),
    ("src_find_program", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + FIND_PROGRAM)], [], 1, [("S1", "pick: t[r]")]),
    ("src_npos_program", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + NPOS_PROGRAM)], [], 1, [("S1", "pick: t[r]")]),
    ("src_find_empty", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + FIND_EMPTY)], [], 1, [("S1", "pick: t[r]")]),
    ("src_index_program", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + INDEX_PROGRAM)], [], 1, [("S2", "pick: g[4]")]),
    ("src_narrow_alias", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + NARROW_ALIAS)], [], 1, [("S1", "pick: u32(i)")]),
    ("src_two_constants", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + TWO_CONSTANTS)], [], 1, [("S1", "pick: t[i]")]),
    ("src_two_globals", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", "#include <vector>\n", "#include <vector>\n#include <string>\n"), ("src/core/note.cpp", SKIP_END, SKIP_END + TWO_GLOBALS)], [], 1, [("S1", "pick: s[r]")]),
    ("src_member_constant", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + "        static constexpr size_t least = 2;\n"),
                             ("src/core/note.cpp", "        constexpr size_t most = 64;\n",
                              "        constexpr size_t most = 64;\n        constexpr size_t least = 64;\n"), ("src/core/note.cpp", SKIP_END, SKIP_END + MEMBER_CONSTANT)],
     [], 1, [("S1", "pick: t[40]")]),
    ("src_size_program", [("sgcl/core/note.h", SKIP_DECL, SKIP_DECL + PICK_DECL), ("src/core/note.cpp", SKIP_END, SKIP_END + SIZE_PROGRAM)], [], 1, [("S1", "pick: t[c.size()]")]),
]


def write_tree(root):
    for rel, text in (("sgcl/core/tiny.h", HEADER), ("tests/tiny.sizes", FACTS)):
        p = os.path.join(root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)


def edit(root, rel, old, new):
    p = os.path.join(root, rel)
    with open(p) as f:
        s = f.read()
    if old is None:
        s += new
    elif old not in s:
        raise AssertionError("the fixture has no `%s` in %s" % (old, rel))
    else:
        s = s.replace(old, new, 1)
    with open(p, "w") as f:
        f.write(s)


CASES = [
    # name, the changes (file, old, new; old None appends), extra arguments, status, the findings: (code, a text
    # the line holds)
    ("clean", [], [], 0, []),
    ("check_off", [("sgcl/core/tiny.h", "if (size() == N) {", "if (size() > N) {")], [], 1,
     [("S1", "_v[size()]"), ("S1", "_set's precondition"), ("S1", "size() + 1")]),
    ("assert_off", [("sgcl/core/tiny.h", '            assert(size() != 0 && "tiny::back: empty");\n', "")], [], 1,
     [("S1", "_v[size() - 1]"), ("S1", "back: size() - 1")]),
    ("untranslated", [("sgcl/core/tiny.h", "    private:", GAP)], [], 1, [("S2", "b - a")]),
    ("argued", [("sgcl/core/tiny.h", "    private:", GAP), ("tests/tiny.sizes", None, "argued gap: b - a -> P3\n")], [], 0, []),
    ("stale", [("tests/tiny.sizes", None, "argued push: a - b -> P3\n")], [], 1, [("S3", "push: a - b")]),
    ("over_decided", [("sgcl/core/tiny.h", "if (size() == N) {", "if (size() > N) {"),
                      ("tests/tiny.sizes", None, "argued push: _v[size()] -> P3\n")], [], 1,
     [("S1", "_v[size()]"), ("S1", "_set's precondition"), ("S1", "size() + 1"), ("S3", "push: _v[size()]")]),
    ("other_call", [("sgcl/core/tiny.h", "    private:", OTHER_CALL)], [], 1, [("S2", "o.back()")]),
    ("other_argued", [("sgcl/core/tiny.h", "    private:", OTHER_CALL), ("tests/tiny.sizes", None, "argued first_of: o.back() -> P6\n")],
     [], 0, []),
    ("argued_lines", [("sgcl/core/tiny.h", "    private:", GAP_LINES), ("tests/tiny.sizes", None, "argued gap: b - a -> P3\n")],
     [], 0, []),
    ("argued_differs", [("sgcl/core/tiny.h", "    private:", GAP_LINES), ("tests/tiny.sizes", None, "argued gap: a - b -> P3\n")],
     [], 1, [("S2", "gap: b -"), ("S3", "gap: a - b")]),
    ("other_size", [("sgcl/core/tiny.h", "    private:", OTHER_SIZE)], [], 1, [("S1", "o.size() - 1")]),
    ("written", [("sgcl/core/tiny.h", "    private:", WRITTEN)], [], 1, [("S2", "size() - j - 1"), ("S2", "size() - j")]),
    ("loop_var", [("sgcl/core/tiny.h", "    private:", LOOP_VAR)], [], 1, [("S1", "size() - i")]),
    ("loop_stale", [("sgcl/core/tiny.h", "    private:", LOOP_STALE)], [], 1,
     [("S1", "_v[size() - 1 - i]"), ("S1", "size() - 1 - i")]),
    ("vacuous", [("tests/tiny.sizes", None, "pre drop (bvult k (_ bv0 64)) -> P4\n")], [], 1,
     [("S5", "drop: _set(size() - k)"), ("S5", "drop: size() - k")]),
    ("missed", [("sgcl/core/tiny.h", "    private:", "        void twice(const T& x) { push(x); push(x); }\n    private:")], [], 1,
     [("S6", "twice: push")]),
    ("described", [("sgcl/core/tiny.h", "    private:", "        void twice(const T& x) { push(x); push(x); }\n    private:"),
                   ("tests/tiny.sizes", None, "mutating ^push$ -> P5\n")], [], 0, []),
    ("unlabelled", [("tests/tiny.sizes", None, "pre drop (bvule k s)\n")], [], 2, []),
    ("lambda_later", [("sgcl/core/tiny.h", "    private:", LAMBDA_LATER)], [], 1,
     [("S1", "_v[size() - 1]"), ("S1", "last_then_clear: size() - 1")]),
    ("bare_arm_size", [("sgcl/core/tiny.h", "    private:", BARE_SIZE)], [], 1, [("S1", "cut: size() - 1")]),
    ("effect_held", [("sgcl/core/tiny.h", "    private:", EFFECT_HELD), ("tests/tiny.sizes", None, BUMP_FACTS)], [], 0, []),
    ("effect_in_arm", [("sgcl/core/tiny.h", "    private:", EFFECT_ARM), ("tests/tiny.sizes", None, BUMP_FACTS)], [], 1,
     [("S1", "put2: _v[size()]")]),
    ("effect_in_loop", [("sgcl/core/tiny.h", "    private:", EFFECT_LOOP), ("tests/tiny.sizes", None, EFFECT_LOOP_FACTS)], [], 0, []),
    ("effect_in_try", [("sgcl/core/tiny.h", "    private:", EFFECT_TRY), ("tests/tiny.sizes", None, BUMP_FACTS)], [], 0, []),
    ("lambda_grows", [("sgcl/core/tiny.h", "    private:", LAMBDA_GROWS), ("tests/tiny.sizes", None, BUMP_FACTS)], [], 1,
     [("S1", "put6: _bump()"), ("S1", "put6: _v[size()]")]),
    ("lambda_called", [("sgcl/core/tiny.h", "    private:", LAMBDA_CALLED), ("tests/tiny.sizes", None, BUMP_FACTS)], [], 1,
     [("S1", "put11: _bump()"), ("S1", "put11: _v[size()]")]),
    ("this_passed", [("sgcl/core/tiny.h", "    [[noreturn]] void tiny_full();\n",
                      "    [[noreturn]] void tiny_full();\n    template<class V> void grow_other(V& v);\n"),
                     ("sgcl/core/tiny.h", "    private:", THIS_PASSED), ("tests/tiny.sizes", None, BUMP_FACTS)], [], 1,
     [("S1", "put7: _v[size()]")]),
    ("this_pointer", [("sgcl/core/tiny.h", "    private:", THIS_POINTER), ("tests/tiny.sizes", None, BUMP_FACTS)], [], 1,
     [("S2", "put9: p->_bump()"), ("S1", "put9: _v[size()]")]),
    ("other_store", [("sgcl/core/tiny.h", "    private:", OTHER_STORE)], [], 1, [("S1", "rest2: o.size() - 1")]),
    ("same_statement_size", [("sgcl/core/tiny.h", "    private:", SAME_STATEMENT_SIZE), ("tests/tiny.sizes", None, BUMP_FACTS)],
     [], 1, [("S1", "put10: _v[size()]")]),
    ("post_before", [("sgcl/core/tiny.h", "    private:", POST_BEFORE), ("tests/tiny.sizes", None, POST_BEFORE_FACTS)], [], 1,
     [("S1", "put8: _v[size()]")]),
    ("this_alias", [("sgcl/core/tiny.h", "    private:", THIS_ALIAS)], [], 1, [("S1", "cut2: size() - 1")]),
    ("this_address", [("sgcl/core/tiny.h", "    private:", THIS_ADDRESS)], [], 1, [("S1", "cut3: size() - 1")]),
    ("local_array", [("sgcl/core/tiny.h", "    private:", LOCAL_ARRAY)], [], 1, [("S1", "peek: tmp[i]")]),
    ("pointer_held", [("sgcl/core/tiny.h", "    private:", POINTER_HELD)], [], 0, []),
    ("pointer_written", [("sgcl/core/tiny.h", "    private:", POINTER_WRITTEN)], [], 1,
     [("S2", "at3: q + 1"), ("S2", "at3: q[i]")]),
    ("rv_array2d", [("sgcl/core/tiny.h", "    private:", RV_ARRAY2D)], [], 1, [("S1", "cell: m[i]"), ("S2", "cell: m[i][0]")]),
    ("array2d_row", [("sgcl/core/tiny.h", "    private:", ARRAY2D_ROW)], [], 1, [("S2", "cell2: m[i][0]")]),
    ("rv_array_ptr", [("sgcl/core/tiny.h", "    private:", RV_ARRAY_PTR)], [], 1, [("S2", "row: q[i]:"), ("S2", "row: q[i][0]")]),
    ("member2d", [("sgcl/core/tiny.h", "        T _v[N];\n", "        T _w[2][N];\n        T _v[N];\n"), ("sgcl/core/tiny.h", "    private:", MEMBER2D)], [], 1,
     [("S1", "col: _w[i]"), ("S2", "col: _w[i][0]")]),
    ("array_ref", [("sgcl/core/tiny.h", "    private:", ARRAY_REF)], [], 0, []),
    ("ref_local", [("sgcl/core/tiny.h", "    private:", REF_LOCAL)], [], 0, []),
    ("array_ref_cast", [("sgcl/core/tiny.h", "    private:", ARRAY_REF_CAST)], [], 1, [("S2", "ref8: r[i]")]),
    ("array_alias", [("sgcl/core/tiny.h", "    private:", ARRAY_ALIAS)], [], 0, []),
    ("rv_other_n", [("sgcl/core/tiny.h", "    private:", RV_OTHER_N)], [], 1, [("S1", "from: _v[i]")]),
    ("rv_same_n", [("sgcl/core/tiny.h", "    private:", RV_SAME_N)], [], 0, []),
    ("other_ns", [("sgcl/core/tiny.h", "namespace sgcl {\n", OTHER_NS_DECL), ("sgcl/core/tiny.h", "    private:", OTHER_NS)], [], 1, [("S1", "from3: _v[i]")]),
    ("other_ns_alias", [("sgcl/core/tiny.h", "namespace sgcl {\n", OTHER_NS_DECL), ("sgcl/core/tiny.h", "    private:", OTHER_NS_ALIAS)], [], 1, [("S1", "from6: _v[i]")]),
    ("alias_template", [("sgcl/core/tiny.h", "namespace sgcl {\n", OTHER_NS_DECL), ("sgcl/core/tiny.h", "    private:", ALIAS_TEMPLATE)], [], 1, [("S1", "from7: _v[i]")]),
    ("using_decl", [("sgcl/core/tiny.h", "namespace sgcl {\n", OTHER_NS_DECL), ("sgcl/core/tiny.h", "    private:", USING_DECL)], [], 1, [("S1", "from8: _v[i]")]),
    ("using_decl_alias", [("sgcl/core/tiny.h", "namespace sgcl {\n", OTHER_NS_DECL), ("sgcl/core/tiny.h", "    private:", USING_DECL_ALIAS)], [], 1, [("S1", "from9: _v[i]")]),
    ("vector_of_class", [VECTOR_INCLUDE, ("sgcl/core/tiny.h", "    private:", VECTOR_OF_CLASS)], [], 1, [("S1", "from4: _v[i]")]),
    ("same_alias", [("sgcl/core/tiny.h", "    private:", SAME_ALIAS)], [], 0, []),
    ("assert_spelled", [NOTE_DECL, ("sgcl/core/tiny.h", "    private:", ASSERT_SPELLED)], [], 1, [("S1", "at5: _v[i]")]),
    ("local_size_store", [("sgcl/core/tiny.h", "    private:", LOCAL_SIZE_STORE)], [], 1, [("S1", "shadow: size() - 1")]),
    ("block_size", [("sgcl/core/tiny.h", "    private:", BLOCK_SIZE)], [], 1, [("S1", "at6: _v[i]")]),
    ("pos_wrap", [("sgcl/core/tiny.h", "    private:", POS_WRAP), ("tests/tiny.sizes", None, POS_WRAP_FACTS)], [], 1, [("S1", "skip2: pos + k")]),
    ("pos_integer", [("sgcl/core/tiny.h", "    private:", POS_INTEGER)], [], 0, []),
    ("no_z3", [], ["--z3", "none"], 77, []),
    ("not_fit", [], ["--mem-mb", "5"], 1, [("S4", "not decided")]),
]


def matches(found, want):
    """every finding wanted once, by its code and a text it holds, no other"""
    left = list(found)
    for code, text in want:
        hit = next((l for l in left if l.startswith(code + " ") and text in l), None)
        if hit is None:
            return False
        left.remove(hit)
    return not left


# the alias declarations of the spellings below as the compilers dump them (Apple clang 21's desugared spelling of
# a qualified name drops the qualifier, clang 23's keeps it): `using oth = other::tiny<T, N>;`, `using self = tiny;`,
# `using self2 = sgcl::tiny<T, N>;`, an alias of oth
OTH_21 = {"kind": "TypeAliasDecl", "name": "oth", "type": {"qualType": "other::tiny<T, N>", "desugaredQualType": "tiny<T, N>"}}
OTH_23 = {"kind": "TypeAliasDecl", "name": "oth", "type": {"qualType": "other::tiny<T, N>"}}
SELF = {"kind": "TypeAliasDecl", "name": "self", "type": {"qualType": "tiny<T, N>"}}
SELF2 = {"kind": "TypeAliasDecl", "name": "self2", "type": {"qualType": "sgcl::tiny<T, N>", "desugaredQualType": "tiny<T, N>"}}
OTH2 = {"kind": "TypeAliasDecl", "name": "oth2", "type": {"qualType": "oth", "desugaredQualType": "tiny<T, N>", "_alias": OTH_21}}

# (the dump's type, as dumped() leaves it, whether it reads as the class) for `resolved` and same_class: the spellings
# Apple clang 21 and Homebrew's clang 23 give in a template's pattern (package 1663)
RESOLVED = [
    ({"qualType": "const other::tiny<T, N>", "desugaredQualType": "const tiny<T, N>"}, False),     # Apple clang
    ({"qualType": "const other::tiny<T, N>"}, False),                                             # clang 23
    ({"qualType": "const oth", "desugaredQualType": "const tiny<T, N>"}, False),     # no declaration: weaker
    ({"qualType": "const oth", "desugaredQualType": "const tiny<T, N>", "_alias": OTH_21}, False),
    ({"qualType": "const oth", "desugaredQualType": "const other::tiny<T, N>", "_alias": OTH_23}, False),
    ({"qualType": "const oth2", "desugaredQualType": "const tiny<T, N>", "_alias": OTH2}, False),
    # an alias template of another namespace: no declaration given, desugared without the namespace by both
    ({"qualType": "const other::tiny_al<T, N>", "desugaredQualType": "const tiny<T, N>"}, False),
    ({"qualType": "const sgcl::tiny<T, N>", "desugaredQualType": "const tiny<T, N>"}, True),
    ({"qualType": "const sgcl::tiny<T, N>"}, True),
    ({"qualType": "const ::sgcl::tiny<T, N>", "desugaredQualType": "const tiny<T, N>"}, True),
    ({"qualType": "const self", "desugaredQualType": "const tiny<T, N>"}, False),    # no declaration: weaker
    ({"qualType": "const self", "desugaredQualType": "const tiny<T, N>", "_alias": SELF}, True),
    ({"qualType": "const self", "desugaredQualType": "const sgcl::tiny<T, N>", "_alias": SELF}, True),
    ({"qualType": "const self2", "desugaredQualType": "const tiny<T, N>", "_alias": SELF2}, True),
    ({"qualType": "const tiny<T, N>"}, True),
]


def resolved_failures(proof_sizes):
    class Facts:
        ns, cls = "sgcl", "tiny"
    out = []
    using = getattr(proof_sizes, "USING_NAMES", set())    # a tool without the set reads no using-declaration
    using.clear()
    for t, want in RESOLVED:
        got = proof_sizes.same_class(Facts, proof_sizes.qual({"type": t}))
        if got != want:
            out.append("resolved: %s read as the class: %s, want %s" % (t, got, want))
    # after `using other::tiny;` an unqualified spelling of the name is another class (weaker); a qualified one and a
    # using-declaration of the class's own namespace change nothing
    for names, t, want in ((["other::tiny"], {"qualType": "tiny<T, N>"}, False),
                           (["other::tiny"], {"qualType": "const al", "desugaredQualType": "const tiny<T, N>",
                                              "_alias": {"name": "al", "type": {"qualType": "tiny<T, N>"}}}, False),
                           (["other::tiny"], {"qualType": "const sgcl::tiny<T, N>"}, True),
                           (["sgcl::tiny"], {"qualType": "tiny<T, N>"}, True),
                           (["std::swap"], {"qualType": "tiny<T, N>"}, True)):
        using.clear()
        using.update(names)
        got = proof_sizes.same_class(Facts, proof_sizes.qual({"type": t}))
        if got != want:
            out.append("resolved: after using %s, %s read as the class: %s, want %s" % (names, t, got, want))
    using.clear()
    # a type that is no class keeps its resolved spelling
    for t, want in (({"qualType": "size_type", "desugaredQualType": "unsigned long"}, "unsigned long"),
                    ({"qualType": "const decimal &", "desugaredQualType": "const sgcl::math::decimal &"},
                     "const sgcl::math::decimal &"),
                    ({"qualType": "vector<int>", "desugaredQualType": "std::vector<int>"}, "std::vector<int>")):
        if proof_sizes.qual({"type": t}) != want:
            out.append("resolved: %s -> %r, want %r" % (t, proof_sizes.qual({"type": t}), want))
    return out


def main():
    # --name=value as --name value (a ctest passes flags so)
    args = sum(([a[:a.index("=")], a[a.index("=") + 1:]] if a.startswith("--") and "=" in a else [a] for a in sys.argv[1:]), [])
    extra, keep, z3 = [], None, None
    while args:
        a = args.pop(0)
        if a in ("--cxx", "--cxx-flags") and args:
            extra += [a, args.pop(0)]
        elif a == "--z3" and args:
            z3 = args.pop(0)
        elif a == "--keep" and args:
            keep = os.path.abspath(args.pop(0))
        else:
            sys.exit("usage: proof_sizes_test.py [--cxx CXX] [--cxx-flags FLAGS] [--z3 PATH] [--keep DIR]")
    sys.path.insert(0, os.path.join(TREE, "tools"))
    sys.dont_write_bytecode = True
    import proof_ast
    import proof_sizes
    unit = resolved_failures(proof_sizes)
    print("%-14s %s" % ("resolved", "FAILED" if unit else "ok"), flush=True)
    try:
        proof_ast.compiler(extra[extra.index("--cxx") + 1] if "--cxx" in extra else None, None)
    except proof_ast.Refused:
        print("proof_sizes_test: no clang: skipped")
        return 77
    z3 = z3 or shutil.which("z3") or ("/opt/homebrew/bin/z3" if os.path.exists("/opt/homebrew/bin/z3") else None)
    if not z3:
        print("proof_sizes_test: no z3 on this machine: skipped, nothing decided")
        return 77
    work = keep or tempfile.mkdtemp(prefix="proof_sizes_test.")
    base = os.path.join(work, "base")
    write_tree(base)
    # a class whose members are defined in a source file (DESIGN 1337)
    sbase = os.path.join(work, "src_base")
    write_source_tree(sbase)

    def run(job):
        tree, (name, changes, more, want_rc, want) = job
        root = os.path.join(work, name)
        shutil.copytree(base if tree == "tiny" else sbase, root)
        for rel, old, new in changes:
            edit(root, rel, old, new)
        facts = os.path.join(root, "tests/tiny.sizes" if tree == "tiny" else "tests/note.sizes")
        z3_args = [] if "--z3" in more else ["--z3", z3]
        r = subprocess.run([sys.executable, "-I", TOOL, facts, "--root", root] + z3_args + more + extra,
                           capture_output=True, text=True, timeout=600)
        found = [l for l in r.stdout.splitlines() if re.match(r"^S\d ", l)]
        ok = r.returncode == want_rc and matches(found, want)
        if name == "clean":
            ok = ok and re.search(r"(\d+) obligations decided by z3 in [\d.]+ s \(\1 hold\)", r.stdout) is not None
        if name == "no_z3":
            ok = ok and "are NOT decided" in r.stdout
        if name in REFUSED_TEXT:
            ok = ok and REFUSED_TEXT[name] in r.stdout + r.stderr
        if name == "src_clean":
            ok = ok and re.search(r"(\d+) obligations decided by z3 in [\d.]+ s \(\1 hold\)", r.stdout) is not None \
                and "src/core/note.cpp:" in r.stdout
        print("%-14s %s" % (name, "ok" if ok else "FAILED"), flush=True)
        return None if ok else "%s: status %d (want %d), findings:\n  %s\nwant %s\n%s" % (
            name, r.returncode, want_rc, "\n  ".join(found), want, r.stdout + r.stderr)

    # the cases run side by side, each in its own tree and its own processes (the one with the 5 MB cap included:
    # its cap is the run's own); a case's line is printed when it ends
    jobs = [("tiny", c) for c in CASES] + [("note", c) for c in SOURCE_CASES]
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, min(8, os.cpu_count() or 1))) as pool:
        failures = [f for f in pool.map(run, jobs) if f]
    if not keep:
        shutil.rmtree(work, ignore_errors=True)
    failures += ["\n".join(unit)] if unit else []
    for f in failures:
        print(f)
    print("proof_sizes_test: %d of %d cases failed" % (len(failures), len(CASES) + len(SOURCE_CASES) + 1))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
