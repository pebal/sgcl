--------------------------------------------------------------------------------
-- SGCL: a C++20 application platform
-- Copyright (c) 2022-2026 Sebastian Nibisz
-- SPDX-License-Identifier: Apache-2.0
--------------------------------------------------------------------------------
import Sgcl.Basic
import Sgcl.Digits
import Sgcl.Money.Parse
/-
Step L-written (tests/math/proof/money.proof): the count `written` of money.cpp's _parse is the length of what
to_string writes of the value the text holds, for every amount text `-?W(.F)?` and every currency; and the
fact that a text is read only when to_string's text of its value is at most 1024 bytes (DESIGN 952), which
step C-text cites.

The models (the transcription no kernel checks; DESIGN 1546):
  * `decLen` is the length of `decimal::to_string` at a scale not below zero (P-decimal's shapes); `n`
    there is the size of `detail::decimal_text`, the digits of the magnitude (P-decimal), here `ndigits`;
  * `moneyLen` is the size of `money::to_string`'s text: the amount rescaled up to the currency's digits
    where it has fewer (P-decimal: the unscaled part times a power of ten), a space, the code's three letters;
  * `written` is the count over the digits `W` of the whole part and `F` of the fraction; `writtenAt`
    (Parse.lean) is the same count as the body computes it over the scan's positions, and `writtenAt_eq` is
    the bridge between the two (the first loop leaves `max 1 (sig W)` digits, `nonzero` is "a digit of W or
    F is not 0", the fraction's count is F's length);
  * the value `_parse` returns is decimal's parse of the amount (P-decimal): unscaled magnitude
    `val (W ++ F)`, scale `F.length`, below zero when the text has the sign and the value is not zero.
`sign` is 1 for a text with the '-' and 0 without, `neg` 1 for a value below zero.
-/
namespace Sgcl.Money

-- untied: decimal::to_string's length, a body of another class (P-decimal)
/-- `decimal::to_string`'s length at a scale `s ≥ 0`, magnitude `u`, `neg` 1 below zero. -/
def decLen (neg u s : Nat) : Nat :=
  neg + (if s = 0 then ndigits u else if s ≥ ndigits u then s + 2 else ndigits u + 1)

-- tie: tests/math/proof/money.proof | to_string() const | fcc6e9ab25d6
/-- `money::to_string`'s length for a currency of `d` digits. -/
def moneyLen (neg u s d : Nat) : Nat :=
  (if s < d then decLen neg (u * 10 ^ (d - s)) d else decLen neg u s) + 1 + 3

-- tie: tests/math/proof/money.proof | _parse(string_view) | 2c5e7ee44d62
/-- The count `written`, over the digit lists. -/
def written (sign : Nat) (W F : List Nat) (d : Nat) : Nat :=
  let scale := if F.length > d then F.length else d
  (if (sig W ≠ 0 ∨ sig F ≠ 0) ∧ sign = 1 then 1 else 0) + max 1 (sig W)
    + (if scale ≠ 0 then 1 + scale else 0) + 4

-- tie: tests/math/proof/money.proof | _parse(string_view) | 2c5e7ee44d62
/-- `added`, the bytes to_string may add to the text. -/
def added (fraction d : Nat) : Nat :=
  if fraction ≥ d then 0 else if fraction ≠ 0 then d - fraction else d + 1

-- untied: the bytes of the text, a term of the statements, no body
/-- The bytes of the text: the sign, the whole digits, the point and the fraction, the space, the code. -/
def textLen (sign : Nat) (W F : List Nat) : Nat :=
  sign + W.length + (if F.length ≠ 0 then 1 + F.length else 0) + 4

-- untied: the sign of the value decimal's parse gives (P-decimal), a term of the statements, no body
/-- The sign of the value read: below zero when the text has the '-' and the value is not zero. -/
def negOf (sign u : Nat) : Nat := if sign = 1 ∧ u ≠ 0 then 1 else 0

theorem ndigits_mul_pow (a k : Nat) (ha : 0 < a) : ndigits (a * 10 ^ k) = ndigits a + k := by
  induction k with
  | zero => simp
  | succ k ih =>
    have hp : 0 < 10 ^ k := Nat.pow_pos (by decide)
    have h : a * 10 ^ (k + 1) = (a * 10 ^ k) * 10 + 0 := by rw [Nat.pow_succ]; simp [Nat.mul_assoc]
    rw [h, ndigits_step _ 0 (Nat.mul_pos ha hp) (by omega), ih]; omega

theorem ndigits_zero : ndigits 0 = 1 := ndigits_small 0 (by omega)

/-- L-written: `written` is the size of what `to_string` writes of the value read. -/
theorem written_eq_moneyLen (sign : Nat) (W F : List Nat) (d : Nat)
    (hWd : ∀ x ∈ W, x < 10) (hFd : ∀ x ∈ F, x < 10) :
    written sign W F d = moneyLen (negOf sign (val (W ++ F))) (val (W ++ F)) F.length d := by
  have hD : ∀ x ∈ W ++ F, x < 10 := by
    intro x hx; rcases List.mem_append.mp hx with h | h
    · exact hWd x h
    · exact hFd x h
  have hn := ndigits_val (W ++ F) hD
  have hz := val_eq_zero_iff (W ++ F)
  have hFle := sig_le F
  by_cases hsw : sig W = 0
  · -- the whole part is zeros
    have hs := sig_append_of_zero W F hsw
    by_cases hu : val (W ++ F) = 0
    · have hsf : sig F = 0 := by rw [← hs]; exact hz.mp hu
      simp only [written, moneyLen, decLen, negOf, hsw, hsf, hu, ndigits_zero, Nat.zero_mul]
      repeat' (first | omega | contradiction | split)
    · have hsf : sig F ≠ 0 := by rw [← hs]; exact fun h => hu (hz.mpr h)
      have hpos : 0 < val (W ++ F) := by omega
      have hm := ndigits_mul_pow (val (W ++ F)) (d - F.length) hpos
      simp only [written, moneyLen, decLen, negOf, hsw, hm, hn, hs]
      repeat' (first | omega | contradiction | split)
  · have hs := sig_append_of_pos W F (by omega)
    have hu : val (W ++ F) ≠ 0 := fun h => by have := hz.mp h; omega
    have hpos : 0 < val (W ++ F) := by omega
    have hm := ndigits_mul_pow (val (W ++ F)) (d - F.length) hpos
    simp only [written, moneyLen, decLen, negOf, hm, hn, hs]
    repeat' (first | omega | contradiction | split)

/-- The prefilter in front of the exact count lets through no text the exact count would refuse. -/
theorem written_le (sign : Nat) (W F : List Nat) (d : Nat) (hW : W ≠ []) :
    written sign W F d ≤ textLen sign W F + added F.length d := by
  have h1 := sig_le W
  have h2 : 1 ≤ W.length := by cases W with | nil => exact absurd rfl hW | cons _ _ => simp
  simp only [written, textLen, added]
  repeat' (first | omega | contradiction | split)

/-- C-text, last sentence (DESIGN 952): a text of at most 1024 bytes passes the check of the written length exactly when
`to_string`'s text of its value is at most 1024 bytes. -/
theorem read_iff_written_fits (sign : Nat) (W F : List Nat) (d : Nat)
    (hW : W ≠ []) (hWd : ∀ x ∈ W, x < 10) (hFd : ∀ x ∈ F, x < 10) :
    ¬ (textLen sign W F + added F.length d > 1024 ∧ written sign W F d > 1024)
      ↔ moneyLen (negOf sign (val (W ++ F))) (val (W ++ F)) F.length d ≤ 1024 := by
  rw [← written_eq_moneyLen sign W F d hWd hFd]
  have := written_le sign W F d hW
  omega


/-! The bridge from the positions of the parse model to the digit lists above: `writtenAt` (Parse.lean, the
count of money.cpp's _parse over the scan's positions) is `written` over the digits the scan read. -/

-- untied: the digit values of the bytes, a term of the statements, no body
/-- The digit values of the bytes [a, e). -/
def digs (t : Bytes) (a e : Nat) : List Nat := (List.range (e - a)).map (fun k => (byteAt t (a + k)).toNat - 48)

theorem digs_length (t : Bytes) (a e : Nat) : (digs t a e).length = e - a := by simp [digs]

theorem digs_nil (t : Bytes) (a e : Nat) (h : e ≤ a) : digs t a e = [] := by
  simp [digs, show e - a = 0 by omega]

theorem digs_cons (t : Bytes) (a e : Nat) (h : a < e) :
    digs t a e = ((byteAt t a).toNat - 48) :: digs t (a + 1) e := by
  unfold digs
  rw [show e - a = (e - (a + 1)) + 1 by omega, List.range_succ_eq_map]
  simp only [List.map_cons, List.map_map, Nat.add_zero, List.cons.injEq, true_and]
  apply List.map_congr_left
  intro k _
  simp only [Function.comp_apply, Nat.succ_eq_add_one]
  rw [show a + (k + 1) = a + 1 + k by omega]

theorem digit_facts (c : UInt8) (h : isDigit c = true) :
    c.toNat - 48 < 10 ∧ (c = 48 ↔ c.toNat - 48 = 0) := by
  simp [isDigit, UInt8.le_iff_toNat_le] at h
  refine ⟨by omega, ⟨fun e => by subst e; rfl, fun e => UInt8.toNat_inj.mp (by simp; omega)⟩⟩

theorem digs_lt (t : Bytes) (a e : Nat) (hd : ∀ k, a ≤ k → k < e → isDigit (byteAt t k) = true) :
    ∀ x ∈ digs t a e, x < 10 := by
  intro x hx
  simp only [digs, List.mem_map, List.mem_range] at hx
  obtain ⟨k, hk, rfl⟩ := hx
  exact (digit_facts _ (hd (a + k) (by omega) (by omega))).1

/-- The first loop of the count (L-first): it stops at the first digit that is not '0', or at the last
digit; what it leaves is the whole part's digits without the zeros in front, one at least, and the digit it
stops at is not '0' exactly when that count holds a digit that is not 0. -/
theorem firstLoop_spec (t : Bytes) (hs : t.size ≤ 1024) (wholeEnd : Nat) (hw : wholeEnd ≤ t.size)
    (first : Nat) (hf : first < wholeEnd)
    (hd : ∀ k, first ≤ k → k < wholeEnd → isDigit (byteAt t k) = true) :
    wholeEnd - (firstLoop t hs wholeEnd hw first hf).1 = max 1 (sig (digs t first wholeEnd)) ∧
      (byteAt t (firstLoop t hs wholeEnd hw first hf).1 ≠ 48 ↔ sig (digs t first wholeEnd) ≠ 0) := by
  have hc := digs_cons t first wholeEnd hf
  have hfd := digit_facts _ (hd first (Nat.le_refl _) hf)
  rw [byteAt_eq t first (by omega)] at hc hfd
  unfold firstLoop
  split
  · next h =>
    simp only [add_eq] at h
    split
    · next h0 =>
      have ih := firstLoop_spec t hs wholeEnd hw (add first 1 (by omega)) (by simp only [add_eq]; omega)
        (fun k a b => hd k (by simp only [add_eq] at a; omega) b)
      simp only [add_eq] at ih
      have hz : t[first].toNat - 48 = 0 := hfd.2.mp h0
      rw [hc, hz]
      simpa [sig] using ih
    · next h0 =>
      have hnz : t[first].toNat - 48 ≠ 0 := fun e => h0 (hfd.2.mpr e)
      have hl := digs_length t (first + 1) wholeEnd
      rw [hc]
      simp only [sig, List.dropWhile_cons, hnz, decide_false, Bool.false_eq_true, ↓reduceIte, List.length_cons, hl]
      rw [byteAt_eq t first (by omega)]
      exact ⟨by omega, ⟨fun _ => by omega, fun _ => h0⟩⟩
  · next h =>
    simp only [add_eq] at h
    have hn : digs t (first + 1) wholeEnd = [] := digs_nil t _ _ (by omega)
    rw [hc, hn, byteAt_eq t first (by omega)]
    by_cases h0 : t[first] = 48
    · have hz := hfd.2.mp h0
      simp [sig, h0]; omega
    · have hnz : t[first].toNat - 48 ≠ 0 := fun e => h0 (hfd.2.mpr e)
      simp [sig, hnz, h0]; omega
termination_by wholeEnd - first
decreasing_by all_goals (simp only [add_eq] at *; omega)

/-- The loop over the fraction: whether a digit of [k, amount_end) is not '0'. -/
theorem fractionNonzero_spec (t : Bytes) (hs : t.size ≤ 1024) (amountEnd : Nat) (he : amountEnd ≤ t.size)
    (k : Nat) (hd : ∀ j, k ≤ j → j < amountEnd → isDigit (byteAt t j) = true) :
    fractionNonzero t hs amountEnd he k = decide (sig (digs t k amountEnd) ≠ 0) := by
  unfold fractionNonzero
  split
  · next h =>
    have hc := digs_cons t k amountEnd h
    have hfd := digit_facts _ (hd k (Nat.le_refl _) h)
    rw [byteAt_eq t k (by omega)] at hc hfd
    split
    · next h0 =>
      have hnz : t[k].toNat - 48 ≠ 0 := fun e => h0 (hfd.2.mpr e)
      rw [hc]; simp [sig, hnz]
    · next h0 =>
      simp only [ne_eq, Decidable.not_not] at h0
      have ih := fractionNonzero_spec t hs amountEnd he (add k 1 (by omega))
        (fun j a b => hd j (by simp only [add_eq] at a; omega) b)
      simp only [add_eq] at ih ⊢
      rw [ih, hc, hfd.2.mp h0]; simp [sig]
  · next h => rw [digs_nil t k amountEnd (by omega)]; simp [sig]
termination_by amountEnd - k
decreasing_by all_goals (simp only [add_eq] at *; omega)

/-- L-written, the bridge: the count of _parse over the scan's positions is `written` over the digits the
scan read: the whole part's, and the fraction's after the point (none without a point). -/
theorem writtenAt_eq (t : Bytes) (hs : t.size ≤ 1024) (amountAt amountEnd : Nat) (he : amountEnd ≤ t.size)
    (s : Scan t amountAt amountEnd) (cd : Nat) (hd : cd ≤ 4) :
    writtenAt t hs amountAt amountEnd he s cd hd
      = written (if s.digitsAt > amountAt then 1 else 0) (digs t s.digitsAt s.wholeEnd)
          (digs t (s.wholeEnd + 1) amountEnd) cd := by
  have h3 := s.h3
  have hF : (digs t (s.wholeEnd + 1) amountEnd).length = s.fraction := by
    rw [digs_length]
    by_cases hz : s.fraction = 0
    · have := s.h6 hz; omega
    · have := (s.h7 hz).1; omega
  have hFd : ∀ j, s.wholeEnd + 1 ≤ j → j < amountEnd → isDigit (byteAt t j) = true := by
    by_cases hz : s.fraction = 0
    · have := s.h6 hz; intro j a b; omega
    · exact (s.h7 hz).2
  have ⟨f1, f2⟩ := firstLoop_spec t hs s.wholeEnd (by omega) s.digitsAt s.h2 s.h5
  have fn := fractionNonzero_spec t hs amountEnd he (s.wholeEnd + 1) hFd
  unfold writtenAt written
  simp only [add_eq, sub_eq, hF, fn, f1]
  rw [← byteAt_eq t _ (by have := (firstLoop t hs s.wholeEnd (by omega) s.digitsAt s.h2).2; omega)]
  by_cases hb : byteAt t (firstLoop t hs s.wholeEnd (by omega) s.digitsAt s.h2).1 ≠ 48
  · have hw := f2.mp hb
    simp only [ne_eq] at hb hw
    simp [hb, hw]
  · have hw : ¬ sig (digs t s.digitsAt s.wholeEnd) ≠ 0 := fun x => hb (f2.mpr x)
    simp only [ne_eq, Decidable.not_not] at hb hw
    simp [hb, hw]

/-- L-written: the count of _parse over the scan's positions is the length of what to_string writes of the
value the text holds (P-decimal: decimal's parse of `-?W(.F)?` gives the unscaled magnitude `val (W ++ F)`
at the scale F.length, below zero where the sign stands and the value is not zero). The hypotheses: `hs` is the
body's own refusal of a text over 1024 bytes (src/math/money.cpp line 92), `he` and `s` are what the scan leaves
(L-scan), `hd` premise P-currency. -/
theorem writtenAt_counts (t : Bytes) (hs : t.size ≤ 1024) (amountAt amountEnd : Nat) (he : amountEnd ≤ t.size)
    (s : Scan t amountAt amountEnd) (cd : Nat) (hd : cd ≤ 4) :
    let W := digs t s.digitsAt s.wholeEnd
    let F := digs t (s.wholeEnd + 1) amountEnd
    writtenAt t hs amountAt amountEnd he s cd hd
      = moneyLen (negOf (if s.digitsAt > amountAt then 1 else 0) (val (W ++ F))) (val (W ++ F)) F.length cd := by
  intro W F
  have hFd : ∀ j, s.wholeEnd + 1 ≤ j → j < amountEnd → isDigit (byteAt t j) = true := by
    by_cases hz : s.fraction = 0
    · have := s.h6 hz; have := s.h3; intro j a b; omega
    · exact (s.h7 hz).2
  rw [writtenAt_eq]
  exact written_eq_moneyLen _ W F cd (digs_lt t _ _ s.h5) (digs_lt t _ _ hFd)

end Sgcl.Money
