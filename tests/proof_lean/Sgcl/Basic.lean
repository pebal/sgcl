--------------------------------------------------------------------------------
-- SGCL: a C++20 application platform
-- Copyright (c) 2022-2026 Sebastian Nibisz
-- SPDX-License-Identifier: Apache-2.0
--------------------------------------------------------------------------------
/-
The operations of C++'s size_t and int64_t a model uses, each asking for the proof that the C++ operation has its
mathematical value: a difference that does not wrap, a sum below 2^64, an int64_t difference or negation that does
not overflow, a conversion of an int64_t to size_t of a value not below zero. A model written with them, and with
`t[i]` (which asks for `i < t.size`), elaborates only when every such proof is given, so "the model
elaborates" is the kernel's check that no index of the body reads past its object and no sum or difference
of sizes wraps (DESIGN 1546; the form (a) of probe 1542). A model is cited by its own name in a proof file
(`checked lean Sgcl.Money.parse`): the definition's value holds every proof, and the axioms the reader of
tools/proof_lean.py collects from it reach each of them.
-/
namespace Sgcl

/-- 2^64, the modulus of `size_t` on the supported targets (LP64). -/
abbrev W : Nat := 18446744073709551616

/-- `a - b` of two `size_t` that does not wrap. -/
@[inline] def sub (a b : Nat) (_h : b ≤ a) : Nat := a - b

/-- `a + b` of two `size_t` that does not wrap. -/
@[inline] def add (a b : Nat) (_h : a + b < 18446744073709551616) : Nat := a + b

/-- `a - b` of two `int64_t` that does not overflow. -/
@[inline] def subI (a b : Int) (_h : -9223372036854775808 ≤ a - b ∧ a - b ≤ 9223372036854775807) : Int := a - b

/-- `size_t(x)` of an `int64_t` x that is not below zero, where the conversion keeps the value. -/
@[inline] def toSize (x : Int) (_h : 0 ≤ x) : Nat := x.toNat

/-- `-x` of an `int64_t` that does not overflow. -/
@[inline] def negI (x : Int) (_h : -9223372036854775808 ≤ -x ∧ -x ≤ 9223372036854775807) : Int := -x

@[simp] theorem sub_eq (a b : Nat) (h : b ≤ a) : sub a b h = a - b := rfl
@[simp] theorem add_eq (a b : Nat) (h : a + b < 18446744073709551616) : add a b h = a + b := rfl
@[simp] theorem toSize_eq (x : Int) (h : 0 ≤ x) : toSize x h = x.toNat := rfl
@[simp] theorem negI_eq (x : Int) (h : -9223372036854775808 ≤ -x ∧ -x ≤ 9223372036854775807) : negI x h = -x := rfl
@[simp] theorem subI_eq (a b : Int) (h : -9223372036854775808 ≤ a - b ∧ a - b ≤ 9223372036854775807) :
    subI a b h = a - b := rfl

abbrev Bytes := Array UInt8

end Sgcl
