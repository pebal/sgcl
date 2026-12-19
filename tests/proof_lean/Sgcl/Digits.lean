--------------------------------------------------------------------------------
-- SGCL: a C++20 application platform
-- Copyright (c) 2022-2026 Sebastian Nibisz
-- SPDX-License-Identifier: Apache-2.0
--------------------------------------------------------------------------------
/-
Decimal digits, as the premises P-decimal and P-big of money's proof speak of them: the value
of a text of digits, and the count of digits a number is written with (`detail::decimal_digits`, the length
of `detail::decimal_text`: 1 for zero). Own definitions over Nat; nothing of Mathlib.
-/
namespace Sgcl

/-- The value of digits written most significant first: what `big_integer::parse` reads. -/
def val (ds : List Nat) : Nat := ds.foldl (fun a d => a * 10 + d) 0

/-- The count of decimal digits of `n`, 1 for zero. -/
def ndigits (n : Nat) : Nat := if n < 10 then 1 else ndigits (n / 10) + 1

/-- The count of digits left when the zeros in front are dropped. -/
def sig (ds : List Nat) : Nat := (ds.dropWhile (· = 0)).length

theorem ndigits_step (a d : Nat) (ha : 0 < a) (hd : d < 10) : ndigits (a * 10 + d) = ndigits a + 1 := by
  rw [ndigits]
  have h1 : ¬ (a * 10 + d < 10) := by omega
  have h2 : (a * 10 + d) / 10 = a := by omega
  simp [h1, h2]

theorem ndigits_foldl (ds : List Nat) (hds : ∀ d ∈ ds, d < 10) (a : Nat) (ha : 0 < a) :
    ndigits (ds.foldl (fun a d => a * 10 + d) a) = ndigits a + ds.length := by
  induction ds generalizing a with
  | nil => simp
  | cons d ds ih =>
    have hd : d < 10 := hds d (by simp)
    have := ih (fun x hx => hds x (by simp [hx])) (a * 10 + d) (by omega)
    simp only [List.foldl_cons, List.length_cons]
    rw [this, ndigits_step a d ha hd]; omega

theorem ndigits_small (d : Nat) (hd : d < 10) : ndigits d = 1 := by
  rw [ndigits]; simp [hd]

/-- The digits a value is written with are the digits it was read from, less the zeros in front, and one
at least. -/
theorem ndigits_val (ds : List Nat) (hds : ∀ d ∈ ds, d < 10) : ndigits (val ds) = max 1 (sig ds) := by
  induction ds with
  | nil => simp [val, sig, ndigits_small]
  | cons d ds ih =>
    have hd : d < 10 := hds d (by simp)
    have htl : ∀ x ∈ ds, x < 10 := fun x hx => hds x (by simp [hx])
    by_cases h0 : d = 0
    · subst h0
      have : val (0 :: ds) = val ds := by simp [val]
      rw [this, ih htl]; simp [sig]
    · have hv : val (d :: ds) = ds.foldl (fun a d => a * 10 + d) d := by simp [val]
      rw [hv, ndigits_foldl ds htl d (by omega), ndigits_small d hd]
      simp [sig, h0]; omega

theorem val_eq_zero_iff (ds : List Nat) : val ds = 0 ↔ sig ds = 0 := by
  induction ds with
  | nil => simp [val, sig]
  | cons d ds ih =>
    by_cases h0 : d = 0
    · subst h0
      have : val (0 :: ds) = val ds := by simp [val]
      rw [this, ih]; simp [sig]
    · have hpos : ∀ (l : List Nat) (a : Nat), 0 < a → 0 < l.foldl (fun a d => a * 10 + d) a := by
        intro l; induction l with
        | nil => intro a ha; simpa using ha
        | cons x l ihl => intro a ha; simp only [List.foldl_cons]; exact ihl _ (by omega)
      have hv : val (d :: ds) = ds.foldl (fun a d => a * 10 + d) d := by simp [val]
      have := hpos ds d (by omega)
      simp [sig, h0, hv]; omega

theorem val_append (xs ys : List Nat) : val (xs ++ ys) = ys.foldl (fun a d => a * 10 + d) (val xs) := by
  simp [val]

theorem sig_le (ds : List Nat) : sig ds ≤ ds.length := by
  induction ds with
  | nil => simp [sig]
  | cons d ds ih =>
    by_cases h0 : d = 0
    · subst h0; simp only [sig] at ih ⊢; simp; omega
    · simp [sig, h0]

theorem sig_append_of_pos (xs ys : List Nat) (h : 0 < sig xs) : sig (xs ++ ys) = sig xs + ys.length := by
  induction xs with
  | nil => simp [sig] at h
  | cons d xs ih =>
    by_cases h0 : d = 0
    · subst h0
      have h' : 0 < sig xs := by simpa [sig] using h
      simpa [sig] using ih h'
    · simp [sig, h0]; omega

theorem sig_append_of_zero (xs ys : List Nat) (h : sig xs = 0) : sig (xs ++ ys) = sig ys := by
  induction xs with
  | nil => simp
  | cons d xs ih =>
    by_cases h0 : d = 0
    · subst h0
      have h' : sig xs = 0 := by simpa [sig] using h
      simpa [sig] using ih h'
    · simp [sig, h0] at h

end Sgcl
