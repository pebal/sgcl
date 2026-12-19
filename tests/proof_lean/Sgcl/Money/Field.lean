--------------------------------------------------------------------------------
-- SGCL: a C++20 application platform
-- Copyright (c) 2022-2026 Sebastian Nibisz
-- SPDX-License-Identifier: Apache-2.0
--------------------------------------------------------------------------------
import Sgcl.Money.Text
import Sgcl.Money.Written
/-
Step C-field of tests/math/proof/money.proof: `format_value` writes `to_string`'s text in its field without
building it, for every amount and every currency. The models are Text.lean's.
-/
namespace Sgcl.Money

theorem rep_if (P : Prop) [Decidable P] (k : Nat) (h : ¬ P → k = 0) :
    (if P then List.replicate k '0' else []) = List.replicate k '0' := by
  split
  · rfl
  · next hp => rw [h hp]; rfl

theorem run_prefix (D : List Char) (Z m : Nat) (hm : m ≤ D.length + Z) :
    run D 0 m = (D ++ List.replicate Z '0').take m := by
  unfold run
  rw [List.take_append, List.take_replicate]
  have e1 : (if 0 < D.length then (D.drop 0).take (m - 0) else []) = D.take m := by
    by_cases h0 : 0 < D.length
    · rw [ite_eq_left h0, List.drop_zero, Nat.sub_zero]
    · rw [ite_eq_right h0]
      have hD : D = [] := List.length_eq_zero_iff.mp (by omega)
      subst hD; simp
  have e2 : (if m > D.length then List.replicate (m - max 0 D.length) '0' else [])
      = List.replicate (min (m - D.length) Z) '0' := by
    have : m - max 0 D.length = min (m - D.length) Z := by omega
    rw [this]; exact rep_if _ _ (by omega)
  rw [e1, e2]

theorem run_suffix (D : List Char) (Z m : Nat) :
    run D m (D.length + Z) = (D ++ List.replicate Z '0').drop m := by
  unfold run
  rw [List.drop_append, List.drop_replicate]
  have e1 : (if m < D.length then (D.drop m).take (D.length + Z - m) else []) = D.drop m := by
    by_cases h : m < D.length
    · rw [ite_eq_left h, List.take_of_length_le (by simp; omega)]
    · rw [ite_eq_right h, List.drop_of_length_le (by omega)]
  have e2 : (if D.length + Z > D.length then List.replicate (D.length + Z - max m D.length) '0' else [])
      = List.replicate (Z - (m - D.length)) '0' := by
    have : D.length + Z - max m D.length = Z - (m - D.length) := by omega
    rw [this]; exact rep_if _ _ (by omega)
  rw [e1, e2]

theorem run_full (D : List Char) (Z : Nat) : run D 0 (D.length + Z) = D ++ List.replicate Z '0' := by
  rw [run_prefix D Z _ (Nat.le_refl _), List.take_of_length_le (by simp)]

/-- The three shapes format_value writes over the digits `D` and `Z` zeros after them are decimal's
to_string of the digits with the zeros appended. -/
theorem shapes_eq (D : List Char) (Z : Nat) (negative zero : Bool) (s : Int) :
    (if negative then ['-'] else []) ++
      (if s ≤ 0 then run D 0 (D.length + Z) ++ (if !zero then List.replicate (-s).toNat '0' else [])
       else if (if s > 0 then s.toNat else 0) ≥ D.length + Z then
         ['0', '.'] ++ List.replicate ((if s > 0 then s.toNat else 0) - (D.length + Z)) '0'
           ++ run D 0 (D.length + Z)
       else run D 0 (D.length + Z - (if s > 0 then s.toNat else 0)) ++ ['.']
           ++ run D (D.length + Z - (if s > 0 then s.toNat else 0)) (D.length + Z))
      = decToString (D ++ List.replicate Z '0') negative zero s := by
  unfold decToString
  rw [run_full, run_suffix, run_prefix D Z _ (by omega)]
  by_cases hs : s ≤ 0
  · simp only [hs, ↓reduceIte]
    cases zero <;> simp
  · have hp : s > 0 := by omega
    simp only [hs, hp, ↓reduceIte, List.length_append, List.length_replicate]

/-- C-field: format_value's body is to_string's text, for every digits text, sign, scale and currency. -/
theorem formatBody_eq (D : List Char) (negative zero : Bool) (scale : Int) (cur : Option (Nat × List Char)) :
    formatBody D negative zero scale cur = moneyToString D negative zero scale cur := by
  cases cur with
  | none =>
    have := shapes_eq D 0 negative zero scale
    simp only [Nat.add_zero, List.replicate_zero, List.append_nil] at this
    simp only [formatBody, moneyToString, Nat.add_zero, List.append_nil, ↓reduceIte, Bool.false_eq_true]
    exact this
  | some dc =>
    obtain ⟨d, code⟩ := dc
    by_cases hu : scale < (d : Int)
    · cases zero
      · have := shapes_eq D ((d : Int) - scale).toNat negative false d
        simp [formatBody, moneyToString, hu] at this ⊢
        rw [← List.append_assoc, this]
      · have := shapes_eq D 0 negative true d
        simp [formatBody, moneyToString, hu] at this ⊢
        rw [← List.append_assoc, this]
    · have := shapes_eq D 0 negative zero scale
      simp [formatBody, moneyToString, hu] at this ⊢
      rw [← List.append_assoc, this]

theorem decToString_length (D : List Char) (negative zero : Bool) (s : Int) :
    (decToString D negative zero s).length
      = (if negative then 1 else 0) +
        (if s ≤ 0 then D.length + (if zero then 0 else (-s).toNat)
         else if s.toNat ≥ D.length then s.toNat + 2 else D.length + 1) := by
  unfold decToString
  cases negative <;> cases zero <;> (repeat' split)
  all_goals (try simp [List.length_take, List.length_drop])
  all_goals (try omega)

/-- C-field, "`length` counts those bytes shape by shape": format_value's `length` is the size of the body
written. `hcode` is premise P-currency: a currency's code is three letters. -/
theorem formatLength_eq (D : List Char) (negative zero : Bool) (scale : Int)
    (cur : Option (Nat × List Char)) (hcode : ∀ d code, cur = some (d, code) → code.length = 3) :
    (formatBody D negative zero scale cur).length = formatLength D.length negative zero scale cur := by
  rw [formatBody_eq]
  cases cur with
  | none =>
    simp only [moneyToString, decToString_length, formatLength]
    cases negative <;> cases zero <;> simp <;> (repeat' (first | omega | contradiction | split | intro _))
  | some dc =>
    obtain ⟨d, code⟩ := dc
    have h3 := hcode d code rfl
    simp only [moneyToString, formatLength]
    by_cases hu : scale < (d : Int)
    · cases zero <;> cases negative <;>
        simp [hu, decToString_length, h3] <;> (repeat' (first | omega | contradiction | split | intro _))
    · cases zero <;> cases negative <;>
        simp [hu, decToString_length, h3] <;> (repeat' (first | omega | contradiction | split | intro _))

/-- The model that elaborates (`formatValueC`, the body with its obligations) gives the text of the model over
natural numbers that the theorems above read. Its hypotheses are formatValueC's, the premises P-target, P-decimal
and P-currency. -/
theorem formatValueC_eq (D : List Char) (negative zero : Bool) (scale : Int) (cur : Option (Nat × List Char))
    (width : Nat) (align fill : Char) (hL : D.length < 72057594037927936)
    (hs : -2147483648 ≤ scale ∧ scale ≤ 2147483647) (hd : (cur.map (·.1)).getD 0 ≤ 4) :
    formatValueC D negative zero scale cur width align fill hL hs hd
      = formatValue D negative zero scale cur width align fill := by
  cases cur with
  | none => rfl
  | some dc => rfl

/-- C-field: format_value puts to_string's text in its field: `pad` fill code points where the width is
larger than the text, all of them before it (right, the default, align 0 or '>'), half of them ('^') or
none ('<' or any other), the rest after it. `hcode` is premise P-currency. The fill is a `Char`, a Unicode
scalar value: a char32_t fill that is none (a surrogate, a value above U+10FFFF) lies outside this theorem, and
P-pad does not say what pad_with writes for it. -/
theorem formatValue_eq (D : List Char) (negative zero : Bool) (scale : Int) (cur : Option (Nat × List Char))
    (width : Nat) (align fill : Char) (hcode : ∀ d code, cur = some (d, code) → code.length = 3) :
    formatValue D negative zero scale cur width align fill =
      (let text := moneyToString D negative zero scale cur
       let pad := if width > text.length then width - text.length else 0
       let how := if align = '\x00' then '>' else align
       let before := if how = '>' then pad else if how = '^' then pad / 2 else 0
       List.replicate before fill ++ text ++ List.replicate (pad - before) fill) := by
  simp only [formatValue, ← formatLength_eq D negative zero scale cur hcode, formatBody_eq]

/-- The two models of `to_string` agree (round 1, the review's M1): the length of `moneyToString`'s text (C-field,
run by the oracle) is `moneyLen` (L-written's count, run by nothing), for a scale not below zero (what parse
gives: L-written's value). The hypotheses are premises: `hD`, the digits are those of the magnitude `u`
(`detail::decimal_text`: `ndigits u` of them, "0" for zero) and `hz`, `sign() == 0` exactly when it is zero
(P-decimal); `hc`, a code of three letters (P-currency). -/
theorem moneyToString_length (D : List Char) (negative zero : Bool) (u s d : Nat) (code : List Char)
    (hD : D.length = ndigits u) (hz : zero = true ↔ u = 0) (hc : code.length = 3) :
    (moneyToString D negative zero (s : Int) (some (d, code))).length
      = moneyLen (if negative then 1 else 0) u s d := by
  have hdn : (d : Int).toNat = d := Int.toNat_natCast d
  have hsn : (s : Int).toNat = s := Int.toNat_natCast s
  by_cases hsd : s < d
  · have hsd' : (s : Int) < (d : Int) := by omega
    have hdz : ¬ ((d : Int) ≤ 0) := by omega
    have hd0 : d ≠ 0 := by omega
    have ht : ((d : Int) - (s : Int)).toNat = d - s := by omega
    cases zero
    · have hu : 0 < u := by
        rcases Nat.eq_zero_or_pos u with h | h
        · exact absurd (hz.mpr h) (by simp)
        · exact h
      have hm := ndigits_mul_pow u (d - s) hu
      simp only [moneyToString, hsd', ↓reduceIte, Bool.false_eq_true, List.length_append, List.length_cons,
        List.length_nil, hc, decToString_length, hdz, hdn, List.length_replicate, ht, hD, moneyLen, hsd, decLen,
        hd0, hm]
      all_goals ((repeat' split) <;> omega)
    · have hu : u = 0 := hz.mp rfl
      subst hu
      simp only [moneyToString, hsd', ↓reduceIte, List.length_append, List.length_cons, List.length_nil, hc,
        decToString_length, hdz, hdn, hD, moneyLen, hsd, decLen, hd0, Nat.zero_mul, ndigits_zero]
      all_goals ((repeat' split) <;> omega)
  · have hsd' : ¬ ((s : Int) < (d : Int)) := by omega
    cases zero <;>
      simp only [moneyToString, hsd', ↓reduceIte, List.length_append, List.length_cons, List.length_nil, hc,
        decToString_length, hsn, hD, moneyLen, hsd, decLen, Bool.false_eq_true] <;>
      (repeat' split) <;> omega

end Sgcl.Money
