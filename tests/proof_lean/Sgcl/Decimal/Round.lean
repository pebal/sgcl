--------------------------------------------------------------------------------
-- SGCL: a C++20 application platform
-- Copyright (c) 2022-2026 Sebastian Nibisz
-- SPDX-License-Identifier: Apache-2.0
--------------------------------------------------------------------------------
import Sgcl.Basic
import Sgcl.Digits
/-
The rounding of `math::decimal` (DESIGN 1574, steps C-round, C-round-div, C-round-pow10 and C-rescale of
tests/math/proof/decimal.proof): `detail::round_away` (sgcl/math/decimal.h), `detail::round_div` and
`detail::round_div_pow10` (src/math/decimal.cpp) and `decimal::rescale`, statement by statement, and the theorems
that each gives the mode's rounding of the exact quotient as docs/sgcl/core/rounding.md defines it (P-modes, a
definition here: `specZ` and `specSticky` below are its sentences over the integers, no code of core).

What stands for what (the transcription no kernel checks; DESIGN 1546):
  * `Int` is `big_integer` (P-big: exact at every size); `n.tdiv d` and `n.tmod d` are `n.div_rem(d)`, the
    quotient cut towards zero and the remainder with the dividend's sign (P-big).
  * round_div's first branch, both operands within int64_t, computes the same expressions on __int128:
    `roundDivWord` below, with the bounds that keep each of them exact (`roundDivWord_exact`), and the theorem
    that it is `roundDiv` there.
  * `q.bit(0)` and `q & 1` are `q % 2 ≠ 0` (the parity, whatever the representation of a negative q).
  * round_away's throw for rounding::unnecessary on an inexact result is `throws`; its value is `away`.
  * `detail::decimal_digits` is `ndigits` of the magnitude ("the decimal digits of |u|, 1 for zero": step L-digits
    argues the body); `detail::pow10(k)` and `times_pow10` are `10 ^ k` (L-digits, P-big).
  * A finite decimal is its unscaled part `u` and its scale `s`, the value u · 10^-s; rescale's scales are int32_t
    and their difference an int64_t (L-scale).
-/
namespace Sgcl.Decimal

/-- core's `rounding`, the eight modes of P-modes. -/
inductive Mode where
  | half_even | half_up | half_down | up | down | ceiling | floor | unnecessary
  deriving DecidableEq, Repr

-- tie: tests/math/proof/decimal.proof | round_away(rounding, bool, bool, int, bool) | f446420e0c20
/-- `detail::round_away(mode, negative, odd, cmp, inexact)`, its value where it returns. -/
def away (mode : Mode) (negative odd : Bool) (cmp : Int) (inexact : Bool) : Bool :=
  match mode with
  | .half_even => decide (cmp > 0) || (decide (cmp = 0) && odd)
  | .half_up => decide (cmp ≥ 0) && inexact
  | .half_down => decide (cmp > 0)
  | .up => inexact
  | .down => false
  | .ceiling => inexact && !negative
  | .floor => inexact && negative
  | .unnecessary => false

-- tie: tests/math/proof/decimal.proof | round_away(rounding, bool, bool, int, bool) | f446420e0c20
/-- Whether `detail::round_away` throws domain_error. -/
def throws (mode : Mode) (inexact : Bool) : Bool :=
  match mode with
  | .unnecessary => inexact
  | _ => false

-- tie: tests/math/proof/decimal.proof | round_div(const big_integer &, const big_integer &, rounding, bool) | da49c967cf33
/-- The remainder against a half of the divisor: -1 below, 0 a tie, 1 above (`(r.abs() << 1) <=> d.abs()`). -/
def cmpHalf (r d : Int) : Int :=
  if 2 * r.natAbs < d.natAbs then -1 else if 2 * r.natAbs = d.natAbs then 0 else 1

-- tie: tests/math/proof/decimal.proof | round_div(const big_integer &, const big_integer &, rounding, bool) | da49c967cf33
/-- `detail::round_div(n, d, mode, sticky)`, d != 0, where it returns: the big path. -/
def roundDiv (n d : Int) (mode : Mode) (sticky : Bool) : Int :=
  let q := n.tdiv d
  let r := n.tmod d
  let negative := decide (n < 0) != decide (d < 0)
  let c := cmpHalf r d
  let cmp := if sticky && decide (c = 0) then 1 else c
  if away mode negative (decide (q % 2 ≠ 0)) cmp (decide (r ≠ 0) || sticky) then
    q + (if negative then -1 else 1)
  else q

-- tie: tests/math/proof/decimal.proof | round_div(const big_integer &, const big_integer &, rounding, bool) | da49c967cf33
/-- Whether `detail::round_div(n, d, mode, sticky)` throws. -/
def roundDivThrows (n d : Int) (mode : Mode) (sticky : Bool) : Bool :=
  throws mode (decide (n.tmod d ≠ 0) || sticky)

-- tie: tests/math/proof/decimal.proof | round_div(const big_integer &, const big_integer &, rounding, bool) | da49c967cf33
/-- round_div's first branch, `sn && sd`: a, b the two int64_t on __int128, q = a / b and r = a % b (C++ cuts
towards zero), ar and ab the magnitudes on unsigned __int128, cmp from 2·ar against ab, the step of ±1. -/
def roundDivWord (a b : Int) (mode : Mode) (sticky : Bool) : Int :=
  let q := a.tdiv b
  let r := a.tmod b
  let negative := decide (a < 0) != decide (b < 0)
  let ar := r.natAbs
  let ab := b.natAbs
  let c : Int := if 2 * ar < ab then -1 else if 2 * ar = ab then 0 else 1
  let cmp := if sticky && decide (c = 0) then 1 else c
  if away mode negative (decide (q % 2 ≠ 0)) cmp (decide (ar ≠ 0) || sticky) then
    q + (if negative then -1 else 1)
  else q

/-- The first branch is exact: for two int64_t (|a|, |b| at most 2^63, b not zero) the quotient, the remainder,
2·ar and the quotient one step further each lie well within 128 bits (2^127), so the __int128 and unsigned
__int128 expressions have their mathematical values. -/
theorem roundDivWord_exact (a b : Int) (ha : a.natAbs ≤ 9223372036854775808)
    (hb : b.natAbs ≤ 9223372036854775808) (hb0 : b ≠ 0) :
    (a.tdiv b).natAbs ≤ 9223372036854775808 ∧ (a.tmod b).natAbs < 9223372036854775808 ∧
    2 * (a.tmod b).natAbs < 18446744073709551616 ∧
    (a.tdiv b).natAbs + 1 < 170141183460469231731687303715884105728 := by
  have hq : (a.tdiv b).natAbs = a.natAbs / b.natAbs := Int.natAbs_tdiv a b
  have hr : (a.tmod b).natAbs = a.natAbs % b.natAbs := Int.natAbs_tmod a b
  have hpos : 0 < b.natAbs := Int.natAbs_pos.mpr hb0
  have h1 : a.natAbs / b.natAbs ≤ a.natAbs := Nat.div_le_self _ _
  have h2 : a.natAbs % b.natAbs < b.natAbs := Nat.mod_lt _ hpos
  rw [hq, hr]
  omega

/-- The first branch gives what the big path gives. -/
theorem roundDivWord_eq (a b : Int) (mode : Mode) (sticky : Bool) :
    roundDivWord a b mode sticky = roundDiv a b mode sticky := by
  simp only [roundDivWord, roundDiv, cmpHalf, ne_eq, Int.natAbs_eq_zero]
  rfl

-- untied: the definition of P-modes (docs/sgcl/core/rounding.md), a statement, no body
/-- Each mode by its definition (docs/sgcl/core/rounding.md), for a divisor above zero: `lo` the whole number at
or below n / d, `hi` the one at or above, the nearer of the two for the half modes and, on a tie, the one away
from zero, towards zero, or the even one; unnecessary has its value only where the quotient is exact. -/
def specZ (mode : Mode) (n d : Int) : Int :=
  let lo := n / d
  let rem := n % d
  let hi := if rem = 0 then lo else lo + 1
  let towardsZero := if 0 ≤ n then lo else hi
  let awayFromZero := if 0 ≤ n then hi else lo
  match mode with
  | .floor => lo
  | .ceiling => hi
  | .down => towardsZero
  | .up => awayFromZero
  | .half_up => if 2 * rem < d then lo else if 2 * rem > d then hi else awayFromZero
  | .half_down => if 2 * rem < d then lo else if 2 * rem > d then hi else towardsZero
  | .half_even => if 2 * rem < d then lo else if 2 * rem > d then hi else if lo % 2 = 0 then lo else hi
  | .unnecessary => lo

-- untied: the definition of P-modes for a value a little more than n / d, a statement, no body
/-- Each mode by its definition for a value x a little more than n / d, n not below zero and d above zero, less
than the next multiple of 1/d (sqrt's call: the true root lies above the whole root by less than one unit of the
last place): lo = n / d below it, lo + 1 above it, x never exact and never a tie, above the half exactly where
2·rem >= d. -/
def specSticky (mode : Mode) (n d : Int) : Int :=
  let lo := n / d
  let rem := n % d
  match mode with
  | .floor => lo
  | .ceiling => lo + 1
  | .down => lo
  | .up => lo + 1
  | .half_up => if 2 * rem < d then lo else lo + 1
  | .half_down => if 2 * rem < d then lo else lo + 1
  | .half_even => if 2 * rem < d then lo else lo + 1
  | .unnecessary => lo

/-- The link of the cut quotient to the floor, for a divisor above zero. -/
theorem tdiv_tmod_floor (n d : Int) (hd : 0 < d) :
    0 ≤ n % d ∧ n % d < d ∧
    ((0 ≤ n ∨ n % d = 0) → n.tdiv d = n / d ∧ n.tmod d = n % d) ∧
    (¬ (0 ≤ n ∨ n % d = 0) → n.tdiv d = n / d + 1 ∧ n.tmod d = n % d - d) := by
  have h1 := (Int.tdiv_eq_ediv : n.tdiv d = _)
  have h2 := (Int.tmod_eq_emod : n.tmod d = _)
  simp only [Int.dvd_iff_emod_eq_zero] at h1 h2
  have h3 := Int.emod_nonneg n (Int.ne_of_gt hd)
  have h4 := Int.emod_lt_of_pos n hd
  have hs : d.sign = 1 := Int.sign_eq_one_of_pos hd
  have hna : (d.natAbs : Int) = d := Int.natAbs_of_nonneg (Int.le_of_lt hd)
  refine ⟨h3, h4, ?_, ?_⟩
  · intro h
    simp only [h, ite_true] at h1 h2
    constructor <;> omega
  · intro h
    simp only [h, ite_false, hs, hna] at h1 h2
    constructor <;> omega

/-- C-round-div: `round_div` without the sticky part gives each mode's rounding of n / d, for every n and
d > 0, wherever it returns. -/
theorem roundDiv_eq_specZ (n d : Int) (hd : 0 < d) (mode : Mode) (hret : roundDivThrows n d mode false = false) :
    roundDiv n d mode false = specZ mode n d := by
  obtain ⟨h3, h4, hA, hB⟩ := tdiv_tmod_floor n d hd
  have hdn : (d.natAbs : Int) = d := Int.natAbs_of_nonneg (Int.le_of_lt hd)
  by_cases hc : 0 ≤ n ∨ n % d = 0
  · obtain ⟨hq, hr⟩ := hA hc
    have hra : ((n % d).natAbs : Int) = n % d := Int.natAbs_of_nonneg h3
    cases mode <;> simp only [roundDivThrows, throws, roundDiv, away, cmpHalf, specZ, hq, hr] at hret ⊢ <;>
      simp at hret ⊢ <;> repeat' (first | omega | contradiction | split)
  · obtain ⟨hq, hr⟩ := hB hc
    have hra : ((n % d - d).natAbs : Int) = d - n % d := by omega
    cases mode <;> simp only [roundDivThrows, throws, roundDiv, away, cmpHalf, specZ, hq, hr] at hret ⊢ <;>
      simp at hret ⊢ <;> repeat' (first | omega | contradiction | split)

/-- rounding::unnecessary throws exactly when n / d is no whole number, and no other mode throws. -/
theorem roundDivThrows_iff (n d : Int) (hd : 0 < d) (mode : Mode) :
    roundDivThrows n d mode false = true ↔ mode = .unnecessary ∧ n % d ≠ 0 := by
  obtain ⟨h3, h4, hA, hB⟩ := tdiv_tmod_floor n d hd
  by_cases hc : 0 ≤ n ∨ n % d = 0
  · obtain ⟨hq, hr⟩ := hA hc
    cases mode <;> simp [roundDivThrows, throws, hr]
  · obtain ⟨hq, hr⟩ := hB hc
    cases mode <;> simp [roundDivThrows, throws, hr] <;> omega

/-- C-round-div with the sticky part (sqrt's call, n the whole root, not below zero, d = 10^extra): the mode's
rounding of a value a little more than n / d, wherever it returns; it returns for every mode but unnecessary. -/
theorem roundDiv_sticky (n d : Int) (hn : 0 ≤ n) (hd : 0 < d) (mode : Mode) (hm : mode ≠ .unnecessary) :
    roundDiv n d mode true = specSticky mode n d ∧ roundDivThrows n d mode true = false := by
  obtain ⟨h3, h4, hA, hB⟩ := tdiv_tmod_floor n d hd
  obtain ⟨hq, hr⟩ := hA (.inl hn)
  have hdn : (d.natAbs : Int) = d := Int.natAbs_of_nonneg (Int.le_of_lt hd)
  have hra : ((n % d).natAbs : Int) = n % d := Int.natAbs_of_nonneg h3
  have hq0 : 0 ≤ n / d := Int.ediv_nonneg hn (Int.le_of_lt hd)
  cases mode <;> simp only [roundDivThrows, throws, roundDiv, away, cmpHalf, specSticky, hq, hr] <;>
    simp at hm ⊢ <;> repeat' (first | omega | contradiction | split)

/-- unnecessary with the sticky part always throws: the value is never exact. -/
theorem roundDiv_sticky_unnecessary (n d : Int) : roundDivThrows n d .unnecessary true = true := by
  simp [roundDivThrows, throws]

theorem cmpHalf_neg (r d : Int) : cmpHalf (-r) (-d) = cmpHalf r d := by
  simp only [cmpHalf, Int.natAbs_neg]

/-- A divisor below zero: the same as for -n and -d. -/
theorem roundDiv_neg_neg (n d : Int) (hd : d ≠ 0) (mode : Mode) :
    roundDiv (-n) (-d) mode false = roundDiv n d mode false := by
  by_cases hn : n = 0
  · subst hn
    cases mode <;> simp [roundDiv, away, cmpHalf] <;> repeat' (first | omega | contradiction | split)
  · have hdiff : (decide (-n < 0) != decide (-d < 0)) = (decide (n < 0) != decide (d < 0)) := by
      by_cases a : n < 0 <;> by_cases b : d < 0 <;> by_cases c : d = 0 <;> simp [a, b] <;> omega
    simp only [roundDiv, Int.neg_tdiv_neg, Int.neg_tmod, Int.tmod_neg, cmpHalf_neg, hdiff, ne_eq,
      Int.neg_eq_zero]

theorem roundDivThrows_neg_neg (n d : Int) (mode : Mode) :
    roundDivThrows (-n) (-d) mode false = roundDivThrows n d mode false := by
  simp only [roundDivThrows, Int.neg_tmod, Int.tmod_neg, ne_eq, Int.neg_eq_zero]

/-- C-round-div for a divisor below zero: the mode's rounding of (-n) / (-d), the same quotient. -/
theorem roundDiv_of_neg (n d : Int) (hd : d < 0) (mode : Mode)
    (hret : roundDivThrows n d mode false = false) :
    roundDiv n d mode false = specZ mode (-n) (-d) := by
  rw [← roundDiv_neg_neg n d (by omega) mode,
    roundDiv_eq_specZ (-n) (-d) (by omega) mode (by rw [roundDivThrows_neg_neg]; exact hret)]

-- tie: tests/math/proof/decimal.proof | round_div_pow10(const big_integer &, const big_integer &, int64_t, rounding) | cdc913394635
/-- `detail::round_div_pow10(n, d, k, mode)`, d != 0, k >= 0, where it returns. -/
def roundDivPow10 (n d : Int) (k : Nat) (mode : Mode) : Int :=
  if k > 18 ∧ ndigits n.natAbs + 1 < ndigits d.natAbs + k then
    if away mode (decide (n < 0) != decide (d < 0)) false (-1) (decide (n ≠ 0)) then
      (if decide (n < 0) != decide (d < 0) then -1 else 1)
    else 0
  else if k = 0 then roundDiv n d mode false
  else roundDiv n (d * 10 ^ k) mode false

-- tie: tests/math/proof/decimal.proof | round_div_pow10(const big_integer &, const big_integer &, int64_t, rounding) | cdc913394635
/-- Whether `detail::round_div_pow10` throws. -/
def roundDivPow10Throws (n d : Int) (k : Nat) (mode : Mode) : Bool :=
  if k > 18 ∧ ndigits n.natAbs + 1 < ndigits d.natAbs + k then throws mode (decide (n ≠ 0))
  else if k = 0 then roundDivThrows n d mode false
  else roundDivThrows n (d * 10 ^ k) mode false

theorem ndigits_pos (m : Nat) : 0 < ndigits m := by
  rw [ndigits]; split <;> omega

theorem lt_pow_ndigits (m : Nat) : m < 10 ^ ndigits m := by
  induction m using Nat.strongRecOn with
  | _ m ih =>
    rw [ndigits]; split
    · next h => simpa using h
    · have := ih (m / 10) (by omega)
      rw [Nat.pow_succ]; omega

theorem pow_ndigits_le (m : Nat) (hm : m ≠ 0) : 10 ^ (ndigits m - 1) ≤ m := by
  induction m using Nat.strongRecOn with
  | _ m ih =>
    rw [ndigits]; split
    · simp; omega
    · have h10 : m / 10 ≠ 0 := by omega
      have := ih (m / 10) (by omega) h10
      have hp := ndigits_pos (m / 10)
      have e : ndigits (m / 10) + 1 - 1 = (ndigits (m / 10) - 1) + 1 := by omega
      rw [e, Nat.pow_succ]; omega

/-- The shortcut's condition puts the dividend below a tenth of the divisor. -/
theorem shortcut_bound (a b k : Nat) (hb : b ≠ 0) (h : ndigits a + 1 < ndigits b + k) :
    10 * a < b * 10 ^ k := by
  have h1 := lt_pow_ndigits a
  have h2 := pow_ndigits_le b hb
  have hp := ndigits_pos b
  have h3 : 10 ^ (ndigits a + 1) ≤ 10 ^ (ndigits b - 1 + k) :=
    Nat.pow_le_pow_right (by omega) (by omega)
  have h4 : 10 ^ (ndigits b - 1 + k) = 10 ^ (ndigits b - 1) * 10 ^ k := by rw [Nat.pow_add]
  have h5 : 10 ^ (ndigits b - 1) * 10 ^ k ≤ b * 10 ^ k := Nat.mul_le_mul_right _ h2
  rw [Nat.pow_succ] at h3
  omega

theorem tdiv_tmod_small (n D : Int) (h1 : -D < n) (h2 : n < D) : n.tdiv D = 0 ∧ n.tmod D = n := by
  by_cases hn : 0 ≤ n
  · exact ⟨Int.tdiv_eq_zero_of_lt hn h2, Int.tmod_eq_of_lt hn h2⟩
  · have e : n = -(-n) := by omega
    have a := Int.tdiv_eq_zero_of_lt (show 0 ≤ -n by omega) (show -n < D by omega)
    have b := Int.tmod_eq_of_lt (show 0 ≤ -n by omega) (show -n < D by omega)
    constructor
    · rw [e, Int.neg_tdiv, a]; rfl
    · rw [e, Int.neg_tmod, b]

/-- A dividend below a tenth of the divisor: what round_div gives (the cut quotient 0, the dropped part below a
half: cmp -1, inexact exactly where n is not zero). -/
theorem roundDiv_small (n D : Int) (hD : 0 < D) (h : -D < 10 * n ∧ 10 * n < D) (mode : Mode) :
    roundDiv n D mode false
      = if away mode (decide (n < 0) != decide (D < 0)) false (-1) (decide (n ≠ 0)) then
          (if decide (n < 0) != decide (D < 0) then -1 else 1) else 0 := by
  obtain ⟨hq, hr⟩ := tdiv_tmod_small n D (by omega) (by omega)
  have hDn : (D.natAbs : Int) = D := Int.natAbs_of_nonneg (Int.le_of_lt hD)
  have hc : cmpHalf n D = -1 := by
    simp only [cmpHalf]; repeat' (first | omega | contradiction | split)
  simp only [roundDiv, hq, hr, hc]
  simp

theorem natAbs_bound (n d : Int) (k : Nat) (hd : 0 < d) (h : 10 * n.natAbs < d.natAbs * 10 ^ k) :
    -(d * 10 ^ k) < 10 * n ∧ 10 * n < d * 10 ^ k := by
  have h' : ((10 * n.natAbs : Nat) : Int) < ((d.natAbs * 10 ^ k : Nat) : Int) := Int.ofNat_lt.mpr h
  rw [Int.natCast_mul, Int.natCast_mul, Int.natCast_pow] at h'
  have hdn : (d.natAbs : Int) = d := Int.natAbs_of_nonneg (by omega)
  rw [hdn] at h'
  have e : ((10 : Nat) : Int) = 10 := rfl
  rw [e] at h'
  omega

/-- C-round-pow10: the shortcut of round_div_pow10 never changes the result (RULES section 5, fast paths). -/
theorem roundDivPow10_eq (n d : Int) (k : Nat) (hd : 0 < d) (mode : Mode) :
    roundDivPow10 n d k mode = roundDiv n (d * 10 ^ k) mode false := by
  unfold roundDivPow10
  have hpow : (0 : Int) < 10 ^ k := Int.pow_pos (by decide)
  have hD : 0 < d * 10 ^ k := Int.mul_pos hd hpow
  split
  · next hc =>
    have hb := shortcut_bound n.natAbs d.natAbs k (by omega) hc.2
    have hbound := natAbs_bound n d k hd hb
    have hdiff : (decide (n < 0) != decide (d * 10 ^ k < 0)) = (decide (n < 0) != decide (d < 0)) := by
      have hx : ¬ d * 10 ^ k < 0 := by omega
      have hy : ¬ d < 0 := by omega
      simp [hx, hy]
    rw [roundDiv_small n (d * 10 ^ k) hD hbound mode, hdiff]
  · split
    · next hk => subst hk; simp
    · rfl

theorem roundDivPow10Throws_eq (n d : Int) (k : Nat) (hd : 0 < d) (mode : Mode) :
    roundDivPow10Throws n d k mode = roundDivThrows n (d * 10 ^ k) mode false := by
  unfold roundDivPow10Throws
  have hpow : (0 : Int) < 10 ^ k := Int.pow_pos (by decide)
  have hD : 0 < d * 10 ^ k := Int.mul_pos hd hpow
  split
  · next hc =>
    have hb := shortcut_bound n.natAbs d.natAbs k (by omega) hc.2
    have hbound := natAbs_bound n d k hd hb
    obtain ⟨hq, hr⟩ := tdiv_tmod_small n (d * 10 ^ k) (by omega) (by omega)
    simp only [roundDivThrows, hr, Bool.or_false]
  · split
    · next hk => subst hk; simp
    · rfl

/-- A divisor below zero (div's call passes the divisor's unscaled part): round_div_pow10 of -n and -d. -/
theorem roundDivPow10_neg_neg (n d : Int) (k : Nat) (hd : d ≠ 0) (mode : Mode) :
    roundDivPow10 (-n) (-d) k mode = roundDivPow10 n d k mode := by
  have hpow : (0 : Int) < 10 ^ k := Int.pow_pos (by decide)
  have hD : d * 10 ^ k ≠ 0 := by
    intro h
    rcases Int.mul_eq_zero.mp h with h1 | h2 <;> omega
  unfold roundDivPow10
  rw [Int.natAbs_neg, Int.natAbs_neg]
  by_cases hc : k > 18 ∧ ndigits n.natAbs + 1 < ndigits d.natAbs + k
  · rw [ite_eq_left hc, ite_eq_left hc]
    by_cases hn : n = 0
    · subst hn
      cases mode <;> simp [away]
    · have hdiff : (decide (-n < 0) != decide (-d < 0)) = (decide (n < 0) != decide (d < 0)) := by
        by_cases a : n < 0 <;> by_cases b : d < 0 <;> simp [a, b] <;> omega
      simp only [hdiff, ne_eq, Int.neg_eq_zero]
  · rw [ite_eq_right hc, ite_eq_right hc]
    by_cases hk : k = 0
    · rw [ite_eq_left hk, ite_eq_left hk]
      exact roundDiv_neg_neg n d hd mode
    · rw [ite_eq_right hk, ite_eq_right hk, Int.neg_mul]
      exact roundDiv_neg_neg n (d * 10 ^ k) hD mode

theorem roundDivPow10Throws_neg_neg (n d : Int) (k : Nat) (mode : Mode) :
    roundDivPow10Throws (-n) (-d) k mode = roundDivPow10Throws n d k mode := by
  unfold roundDivPow10Throws
  rw [Int.natAbs_neg, Int.natAbs_neg]
  by_cases hc : k > 18 ∧ ndigits n.natAbs + 1 < ndigits d.natAbs + k
  · rw [ite_eq_left hc, ite_eq_left hc]
    simp only [ne_eq, Int.neg_eq_zero]
  · rw [ite_eq_right hc, ite_eq_right hc]
    by_cases hk : k = 0
    · rw [ite_eq_left hk, ite_eq_left hk]
      exact roundDivThrows_neg_neg n d mode
    · rw [ite_eq_right hk, ite_eq_right hk, Int.neg_mul]
      exact roundDivThrows_neg_neg n (d * 10 ^ k) mode

/-- C-round-pow10 for every divisor but zero: round_div_pow10 gives what round_div over d·10^k gives, the shortcut
included. -/
theorem roundDivPow10_eq_ne (n d : Int) (k : Nat) (hd : d ≠ 0) (mode : Mode) :
    roundDivPow10 n d k mode = roundDiv n (d * 10 ^ k) mode false := by
  have hpow : (0 : Int) < 10 ^ k := Int.pow_pos (by decide)
  have hD : d * 10 ^ k ≠ 0 := by
    intro h
    rcases Int.mul_eq_zero.mp h with h1 | h2 <;> omega
  by_cases hpos : 0 < d
  · exact roundDivPow10_eq n d k hpos mode
  · rw [← roundDivPow10_neg_neg n d k hd mode, roundDivPow10_eq (-n) (-d) k (by omega) mode, Int.neg_mul,
      roundDiv_neg_neg n (d * 10 ^ k) hD mode]

theorem roundDivPow10Throws_eq_ne (n d : Int) (k : Nat) (hd : d ≠ 0) (mode : Mode) :
    roundDivPow10Throws n d k mode = roundDivThrows n (d * 10 ^ k) mode false := by
  by_cases hpos : 0 < d
  · exact roundDivPow10Throws_eq n d k hpos mode
  · rw [← roundDivPow10Throws_neg_neg n d k mode, roundDivPow10Throws_eq (-n) (-d) k (by omega) mode, Int.neg_mul,
      roundDivThrows_neg_neg n (d * 10 ^ k) mode]

-- tie: tests/math/proof/decimal.proof | rescale(int32_t, rounding) const | 27009df4a58a
/-- `decimal::rescale(scale, mode)` of the finite decimal (u, s): the new unscaled part. -/
def rescale (u s s' : Int) (mode : Mode) : Int :=
  if s' = s then u
  else if s' > s then u * 10 ^ (s' - s).toNat
  else roundDivPow10 u 1 (s - s').toNat mode

-- tie: tests/math/proof/decimal.proof | rescale(int32_t, rounding) const | 27009df4a58a
/-- Whether `decimal::rescale` throws. -/
def rescaleThrows (u s s' : Int) (mode : Mode) : Bool :=
  decide (s' < s) && roundDivPow10Throws u 1 (s - s').toNat mode

/-- C-rescale: rescale to fewer places is the mode's rounding of u / 10^(s - s') ("rounded by mode when that drops
digits"), wherever it returns. -/
theorem rescale_down (u s s' : Int) (mode : Mode) (h : s' < s) (hret : rescaleThrows u s s' mode = false) :
    rescale u s s' mode = specZ mode u (10 ^ (s - s').toNat) := by
  have hpow : (0 : Int) < 10 ^ (s - s').toNat := Int.pow_pos (by decide)
  unfold rescale
  rw [ite_eq_right (by omega), ite_eq_right (by omega), roundDivPow10_eq u 1 _ (by decide) mode, Int.one_mul]
  apply roundDiv_eq_specZ _ _ hpow
  have := hret
  simp only [rescaleThrows, decide_eq_true h, Bool.true_and] at this
  rw [roundDivPow10Throws_eq u 1 _ (by decide) mode, Int.one_mul] at this
  exact this

/-- C-rescale: rescale to more places is exact, the unscaled part times the power of ten ("exact when it adds
zeros"), and never throws. -/
theorem rescale_up (u s s' : Int) (mode : Mode) (h : s ≤ s') :
    rescale u s s' mode = u * 10 ^ (s' - s).toNat ∧ rescaleThrows u s s' mode = false := by
  refine ⟨?_, by simp [rescaleThrows]; omega⟩
  unfold rescale
  by_cases e : s' = s
  · subst e; simp
  · rw [ite_eq_right e, ite_eq_left (by omega)]

/-- rescale to fewer places throws exactly for rounding::unnecessary when a dropped digit is not zero. -/
theorem rescaleThrows_iff (u s s' : Int) (mode : Mode) (h : s' < s) :
    rescaleThrows u s s' mode = true ↔ mode = .unnecessary ∧ u % 10 ^ (s - s').toNat ≠ 0 := by
  have hpow : (0 : Int) < 10 ^ (s - s').toNat := Int.pow_pos (by decide)
  simp only [rescaleThrows, decide_eq_true h, Bool.true_and]
  rw [roundDivPow10Throws_eq u 1 _ (by decide) mode, Int.one_mul]
  exact roundDivThrows_iff u _ hpow mode

/- The table of docs/sgcl/core/rounding.md, computed by the kernel from the model. -/
theorem rounding_table_1 : roundDiv 25 10 .half_even false = 2 ∧ roundDiv 35 10 .half_even false = 4 ∧
    roundDiv (-25) 10 .half_even false = -2 := by decide
theorem rounding_table_2 : roundDiv 25 10 .half_up false = 3 ∧ roundDiv (-25) 10 .half_up false = -3 := by decide
theorem rounding_table_3 : roundDiv 25 10 .half_down false = 2 ∧ roundDiv (-25) 10 .half_down false = -2 := by decide
theorem rounding_table_4 : roundDiv 21 10 .up false = 3 ∧ roundDiv (-21) 10 .up false = -3 := by decide
theorem rounding_table_5 : roundDiv 29 10 .down false = 2 ∧ roundDiv (-29) 10 .down false = -2 := by decide
theorem rounding_table_6 : roundDiv 21 10 .ceiling false = 3 ∧ roundDiv (-29) 10 .ceiling false = -2 := by decide
theorem rounding_table_7 : roundDiv 29 10 .floor false = 2 ∧ roundDiv (-21) 10 .floor false = -3 := by decide
theorem rounding_table_8 : roundDiv 15 10 .half_down true = 2 := by decide

end Sgcl.Decimal
