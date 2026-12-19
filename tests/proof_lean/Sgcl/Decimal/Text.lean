--------------------------------------------------------------------------------
-- SGCL: a C++20 application platform
-- Copyright (c) 2022-2026 Sebastian Nibisz
-- SPDX-License-Identifier: Apache-2.0
--------------------------------------------------------------------------------
import Sgcl.Digits
/-
The digit loops of `math::decimal`'s text (DESIGN 1574, step C-digits of tests/math/proof/decimal.proof):
`detail::wide_digits` (src/math/decimal.cpp), which writes the digits of a magnitude below 2^128 backwards, and
`decimal::to_string`'s layout of those digits with its length.

What stands for what (the transcription no kernel checks; DESIGN 1546):
  * `wide_digits(end, m)` writes, from `end` backwards, the digits `wideDigits m` most significant first; the
    loop `while (m >> 64)` is the branch `m ≥ 2^64`, its `div_1` by 10^19 the quotient and remainder (P-limbs), its
    inner loop the 19 digits of the remainder with zeros in front (`fixedDigits r 19`), and the `do … while (v)`
    over the last 64-bit word is `lowDigits` (one digit at least).
  * A digit d is the byte '0' + d; a text is the list of its characters.
  * to_string's digits are `decimal_text`'s, the digits of |u| (L-text: wide_digits below 2^128, append_digits
    past it, both the magnitude's digits with no zero in front); `neg` is u below zero, `zero` u zero, `n` the
    count of digits and `s` the scale (an int32_t).
-/
namespace Sgcl.Decimal

-- tie: tests/math/proof/decimal.proof | wide_digits(char *, Wide) | 957e5e187816
/-- The `do … while (v)` loop over the last word: the digits of v, one at least. -/
def lowDigits (v : Nat) : List Nat := if v < 10 then [v] else lowDigits (v / 10) ++ [v % 10]

-- tie: tests/math/proof/decimal.proof | wide_digits(char *, Wide) | 957e5e187816
/-- The inner loop over a remainder of `div_1`: its k digits with zeros in front. -/
def fixedDigits (r : Nat) : Nat → List Nat
  | 0 => []
  | k + 1 => fixedDigits (r / 10) k ++ [r % 10]

-- tie: tests/math/proof/decimal.proof | wide_digits(char *, Wide) | 957e5e187816
/-- `wide_digits(end, m)`: the digits it writes, most significant first. -/
def wideDigits (m : Nat) : List Nat :=
  if m < 18446744073709551616 then lowDigits m
  else wideDigits (m / 10000000000000000000) ++ fixedDigits (m % 10000000000000000000) 19

theorem val_snoc (xs : List Nat) (d : Nat) : val (xs ++ [d]) = val xs * 10 + d := by
  rw [val_append]; rfl

theorem foldl_shift (ys : List Nat) (a : Nat) :
    ys.foldl (fun a d => a * 10 + d) a = a * 10 ^ ys.length + ys.foldl (fun a d => a * 10 + d) 0 := by
  induction ys generalizing a with
  | nil => simp
  | cons y ys ih =>
    simp only [List.foldl_cons, List.length_cons]
    rw [ih (a * 10 + y), ih (0 * 10 + y), Nat.pow_succ, Nat.add_mul, Nat.mul_assoc]
    simp only [Nat.zero_mul, Nat.zero_add]
    rw [Nat.mul_comm 10 (10 ^ ys.length)]
    omega

/-- The value of two digit lists one after the other. -/
theorem val_append_len (xs ys : List Nat) : val (xs ++ ys) = val xs * 10 ^ ys.length + val ys := by
  rw [val_append, foldl_shift]; rfl

theorem ndigits_div_ten (n : Nat) (h : 10 ≤ n) : ndigits n = ndigits (n / 10) + 1 := by
  rw [ndigits]; simp only [show ¬ n < 10 by omega, ite_false]

theorem lowDigits_spec (v : Nat) :
    val (lowDigits v) = v ∧ (lowDigits v).length = ndigits v ∧ ∀ d ∈ lowDigits v, d < 10 := by
  induction v using Nat.strongRecOn with
  | _ v ih =>
    rw [lowDigits]
    by_cases h : v < 10
    · simp only [h, ite_true]
      refine ⟨by simp [val], by rw [ndigits]; simp [h], by simp; omega⟩
    · simp only [h, ite_false]
      obtain ⟨h1, h2, h3⟩ := ih (v / 10) (by omega)
      refine ⟨?_, ?_, ?_⟩
      · rw [val_snoc, h1]; omega
      · rw [List.length_append, h2, ndigits_div_ten v (by omega)]; rfl
      · intro d hd
        rcases List.mem_append.mp hd with hl | hr
        · exact h3 d hl
        · simp at hr; omega

theorem fixedDigits_spec (r k : Nat) :
    val (fixedDigits r k) = r % 10 ^ k ∧ (fixedDigits r k).length = k ∧ ∀ d ∈ fixedDigits r k, d < 10 := by
  induction k generalizing r with
  | zero => simp [fixedDigits, val, Nat.mod_one]
  | succ k ih =>
    obtain ⟨h1, h2, h3⟩ := ih (r / 10)
    simp only [fixedDigits]
    refine ⟨?_, ?_, ?_⟩
    · rw [val_snoc, h1, Nat.pow_succ, Nat.mul_comm (10 ^ k) 10, Nat.mod_mul, Nat.mul_comm]
      omega
    · simp [h2]
    · intro d hd
      rcases List.mem_append.mp hd with hl | hr
      · exact h3 d hl
      · simp at hr; omega

theorem ndigits_div_pow (n k : Nat) (h : 10 ^ k ≤ n) : ndigits n = ndigits (n / 10 ^ k) + k := by
  induction k generalizing n with
  | zero => simp
  | succ k ih =>
    have hk : 10 ^ k ≤ n / 10 := by
      rw [Nat.le_div_iff_mul_le (by decide)]
      rw [Nat.pow_succ] at h; exact h
    have hpos : 0 < 10 ^ k := Nat.pow_pos (by decide)
    have h10 : 10 ≤ n := by
      have : 10 ^ k * 10 ≤ n := by rw [Nat.pow_succ] at h; exact h
      have : 10 ≤ 10 ^ k * 10 := by
        have := Nat.mul_le_mul_right 10 (show 1 ≤ 10 ^ k by omega)
        omega
      omega
    rw [ndigits_div_ten n h10, ih (n / 10) hk, Nat.div_div_eq_div_mul, Nat.pow_succ, Nat.mul_comm (10 ^ k) 10]
    omega

/-- C-digits: wide_digits writes m's decimal digits, most significant first: their value is m, they are as many as
`ndigits m` (no zero in front, one digit for zero), each below 10. -/
theorem wideDigits_spec (m : Nat) :
    val (wideDigits m) = m ∧ (wideDigits m).length = ndigits m ∧ ∀ d ∈ wideDigits m, d < 10 := by
  induction m using Nat.strongRecOn with
  | _ m ih =>
    rw [wideDigits]
    by_cases h : m < 18446744073709551616
    · simp only [h, ite_true]
      exact lowDigits_spec m
    · simp only [h, ite_false]
      obtain ⟨h1, h2, h3⟩ := ih (m / 10000000000000000000) (by omega)
      obtain ⟨f1, f2, f3⟩ := fixedDigits_spec (m % 10000000000000000000) 19
      have e : (10 : Nat) ^ 19 = 10000000000000000000 := by decide
      refine ⟨?_, ?_, ?_⟩
      · rw [val_append_len, h1, f1, f2, e, Nat.mod_mod]
        omega
      · rw [List.length_append, h2, f2, ndigits_div_pow m 19 (by rw [e]; omega), e]
      · intro d hd
        rcases List.mem_append.mp hd with hl | hr
        · exact h3 d hl
        · exact f3 d hr

theorem ndigits_le (m k : Nat) (hk : 1 ≤ k) (h : m < 10 ^ k) : ndigits m ≤ k := by
  induction k generalizing m with
  | zero => omega
  | succ k ih =>
    by_cases hm : m < 10
    · rw [ndigits]; simp only [hm, ite_true]; omega
    · rw [ndigits_div_ten m (by omega)]
      by_cases hk0 : k = 0
      · subst hk0; simp at h; omega
      · have : m / 10 < 10 ^ k := by
          rw [Nat.div_lt_iff_lt_mul (by decide)]
          rw [Nat.pow_succ] at h; exact h
        have := ih (m / 10) (by omega) this
        omega

/-- L-text: below 2^128 wide_digits writes at most 39 digits, so room + 40 holds them. -/
theorem wideDigits_length_le (m : Nat) (h : m < 340282366920938463463374607431768211456) :
    (wideDigits m).length ≤ 39 := by
  rw [(wideDigits_spec m).2.1]
  apply ndigits_le m 39 (by decide)
  have e : (340282366920938463463374607431768211456 : Nat) < 10 ^ 39 := by decide
  omega

-- tie: tests/math/proof/decimal.proof | to_string() const | 1a0407003626
/-- A digit as to_string writes it. -/
def chars (D : List Nat) : List Char := D.map (fun d => Char.ofNat (48 + d))

-- tie: tests/math/proof/decimal.proof | to_string() const | 1a0407003626
/-- `to_string`'s `length`: negative + n plus -scale zeros (none for zero), or scale + 2, or n + 1. -/
def toStringLen (neg zero : Bool) (n : Nat) (s : Int) : Nat :=
  (if neg then 1 else 0) +
    (if s ≤ 0 then n + (if zero then 0 else (-s).toNat) else if n ≤ s.toNat then s.toNat + 2 else n + 1)

-- tie: tests/math/proof/decimal.proof | to_string() const | 1a0407003626
/-- What `write` appends: the '-', then the digits and -scale zeros, or "0.", scale - n zeros and the digits, or
the digits with the point before the last scale of them. -/
def toStringText (neg zero : Bool) (D : List Nat) (s : Int) : List Char :=
  (if neg then ['-'] else []) ++
    (if s ≤ 0 then chars D ++ (if zero then [] else List.replicate (-s).toNat '0')
     else if D.length ≤ s.toNat then ['0', '.'] ++ List.replicate (s.toNat - D.length) '0' ++ chars D
     else chars (D.take (D.length - s.toNat)) ++ ['.'] ++ chars (D.drop (D.length - s.toNat)))

/-- L-text: the length to_string computes before it writes is the length of what it writes. -/
theorem toStringText_length (neg zero : Bool) (D : List Nat) (s : Int) :
    (toStringText neg zero D s).length = toStringLen neg zero D.length s := by
  unfold toStringText toStringLen
  by_cases hs : s ≤ 0
  · cases neg <;> cases zero <;> simp [hs, chars] <;> omega
  · by_cases hn : D.length ≤ s.toNat
    · cases neg <;> simp [hs, hn, chars] <;> omega
    · cases neg <;> simp [hs, hn, chars] <;> omega

-- untied: the parts of the text the grammar reads, a term of the statements, no body
/-- The text's whole digits and fraction digits, as `-?digits(.digits)?` reads them. -/
def textParts (zero : Bool) (D : List Nat) (s : Int) : List Nat × List Nat :=
  if s ≤ 0 then (D ++ (if zero then [] else List.replicate (-s).toNat 0), [])
  else if D.length ≤ s.toNat then ([0], List.replicate (s.toNat - D.length) 0 ++ D)
  else (D.take (D.length - s.toNat), D.drop (D.length - s.toNat))

theorem val_replicate_zero (k : Nat) (ys : List Nat) : val (List.replicate k 0 ++ ys) = val ys := by
  induction k with
  | zero => simp
  | succ k ih =>
    have : val (List.replicate (k + 1) 0 ++ ys) = val (List.replicate k 0 ++ ys) := by
      simp [List.replicate_succ, val]
    rw [this, ih]

theorem val_zeros (k : Nat) : val (List.replicate k 0) = 0 := by
  have := val_replicate_zero k []
  simpa [val] using this

/-- C-digits: to_string's text is the sign, the whole digits, and the point before the fraction digits where there
are any; read as `-?digits(.digits)?` reads them, their value at the scale of the fraction's count is the value
written: |u| · 10^-s at a scale not above zero (|u| · 10^(-s) at scale 0, |u| alone for zero), and |u| at scale s
above zero. -/
theorem toStringText_parts (neg zero : Bool) (D : List Nat) (s : Int) (hD : D ≠ []) :
    toStringText neg zero D s =
      (if neg then ['-'] else []) ++ chars (textParts zero D s).1 ++
        (if (textParts zero D s).2 = [] then [] else '.' :: chars (textParts zero D s).2) ∧
    val ((textParts zero D s).1 ++ (textParts zero D s).2)
      = val D * 10 ^ (if s ≤ 0 ∧ zero = false then (-s).toNat else 0) ∧
    (textParts zero D s).2.length = (if s ≤ 0 then 0 else s.toNat) := by
  unfold toStringText textParts
  by_cases hs : s ≤ 0
  · simp only [hs, ite_true, List.append_nil, List.length_nil]
    refine ⟨?_, ?_, by simp⟩
    · cases zero <;> simp [chars, List.map_append, List.map_replicate]
    · cases zero
      · simp only [Bool.false_eq_true, ite_false]
        rw [val_append_len, val_zeros, List.length_replicate]
        simp
      · simp
  · simp only [hs, ite_false]
    by_cases hn : D.length ≤ s.toNat
    · simp only [hn, ite_true]
      have hne : List.replicate (s.toNat - D.length) 0 ++ D ≠ [] := by simp [hD]
      refine ⟨?_, ?_, ?_⟩
      · simp only [hne, ite_false]
        simp [chars, List.map_append, List.map_replicate]
      · rw [show ([0] ++ (List.replicate (s.toNat - D.length) 0 ++ D)) = List.replicate (s.toNat - D.length + 1) 0 ++ D by
          simp [List.replicate_succ]]
        rw [val_replicate_zero]; simp
      · simp; omega
    · simp only [hn, ite_false]
      have hne : D.drop (D.length - s.toNat) ≠ [] := by
        intro h0
        have := congrArg List.length h0
        simp at this; omega
      refine ⟨?_, ?_, ?_⟩
      · simp only [hne, ite_false]
        simp [chars]
      · rw [List.take_append_drop]; simp
      · simp; omega

end Sgcl.Decimal
