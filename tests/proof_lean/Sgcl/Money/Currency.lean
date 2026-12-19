--------------------------------------------------------------------------------
-- SGCL: a C++20 application platform
-- Copyright (c) 2022-2026 Sebastian Nibisz
-- SPDX-License-Identifier: Apache-2.0
--------------------------------------------------------------------------------
import Sgcl.Basic
/-
Steps C-currency and C-units of tests/math/proof/money.proof.

The models (the transcription no kernel checks; DESIGN 1546):
  * a currency is `Option Nat` (its code; `none` is no currency, `!c`), and `==` of two is `=` (P-currency:
    == compares the codes, no currency equal only to itself);
  * `common(op, a, b)` (src/math/money.cpp) returns the currency or throws through `mismatch`, which is
    [[noreturn]] (P-std): `Except`, the error holding both currencies, which the message names;
  * `operator+` and `operator-` take the currency from `common` first, which may throw, then the exact sum
    or difference (P-decimal: + and - of decimals are exact); the amount is an `Int`, the two operands at
    one scale (the larger: P-decimal), and only whether it is zero matters to the invariant I2;
  * `units_of(amount, digits, who)` over a finite decimal (u, s): `rescale(digits, rounding::down)` is the
    unscaled part times 10^(digits - s) where digits >= s, and u cut towards zero by 10^(s - digits)
    otherwise (P-decimal's rescale, P-rounding's down); `a == amount` compares the values, here
    a * 10^(s - digits) = u; a throw is `none`;
  * `minor_units` gives units_of's result where int64_t holds it (P-big: to_int64), and throws (`none`)
    otherwise.
-/
namespace Sgcl.Money

-- tie: tests/math/proof/money.proof | common(const char *, const SELF &, const SELF &) | 3402f9b32da9
/-- `common(op, a, b)`: the currency of a + b, or the throw with both. -/
def common (a b : Option Nat) : Except (Option Nat × Option Nat) (Option Nat) :=
  if a = b ∨ b = none then .ok a
  else if a = none then .ok b
  else .error (a, b)

/-- C-currency: the shared currency, or the other's when one side is of no currency; a throw naming both
exactly for two different currencies. -/
theorem common_spec (a b : Option Nat) :
    (a = b → common a b = .ok a) ∧
    (b = none → common a b = .ok a) ∧
    (a = none → common a b = .ok b) ∧
    (a ≠ none → b ≠ none → a ≠ b → common a b = .error (a, b)) := by
  unfold common
  refine ⟨?_, ?_, ?_, ?_⟩
  · intro h; simp [h]
  · intro h; simp [h]
  · intro h; subst h; by_cases hb : b = none <;> simp [hb, eq_comm]
  · intro ha hb hab; simp [ha, hb, hab]

/-- A money: the amount and the currency. -/
structure M where
  amount : Int
  currency : Option Nat

-- untied: the invariant I2 of the proof file, a statement, no body
/-- I2: an amount of no currency is zero. -/
def I2 (m : M) : Prop := m.currency = none → m.amount = 0

-- tie: tests/math/proof/money.proof | friend operator+(const SELF &, const SELF &) | 90008fcff880
/-- `operator+`: the currency first, which may throw; then the exact sum. -/
def plus (a b : M) : Except (Option Nat × Option Nat) M :=
  match common a.currency b.currency with
  | .error e => .error e
  | .ok c => .ok ⟨a.amount + b.amount, c⟩

-- tie: tests/math/proof/money.proof | friend operator-(const SELF &, const SELF &) | 084241694908
/-- `operator-`: the currency first, which may throw; then the exact difference. -/
def minus (a b : M) : Except (Option Nat × Option Nat) M :=
  match common a.currency b.currency with
  | .error e => .error e
  | .ok c => .ok ⟨a.amount - b.amount, c⟩

/-- C-currency, the invariant: a sum of two moneys that hold I2 holds I2. `ha` and `hb` are the invariant on
entry, `h` the case the theorem speaks of (the sum returns). -/
theorem plus_I2 (a b r : M) (ha : I2 a) (hb : I2 b) (h : plus a b = .ok r) : I2 r := by
  obtain ⟨aa, ac⟩ := a
  obtain ⟨ba, bc⟩ := b
  simp only [plus, common, I2] at *
  intro hr
  by_cases h1 : ac = bc ∨ bc = none
  · simp [h1] at h
    subst h
    simp only at hr
    have h2 : bc = none := by
      rcases h1 with h1 | h1
      · rw [← h1]; exact hr
      · exact h1
    have := ha hr; have := hb h2; simp only; omega
  · by_cases h2 : ac = none
    · subst h2
      simp only [h1, ↓reduceIte] at h
      simp at h
      subst h
      exact absurd (Or.inr hr) h1
    · simp only [h1, h2, ↓reduceIte] at h
      simp at h

/-- C-currency, the invariant: a difference of two moneys that hold I2 holds I2. `ha` and `hb` are the
invariant on entry, `h` the case the theorem speaks of (the difference returns). -/
theorem minus_I2 (a b r : M) (ha : I2 a) (hb : I2 b) (h : minus a b = .ok r) : I2 r := by
  obtain ⟨aa, ac⟩ := a
  obtain ⟨ba, bc⟩ := b
  simp only [minus, common, I2] at *
  intro hr
  by_cases h1 : ac = bc ∨ bc = none
  · simp [h1] at h
    subst h
    simp only at hr
    have h2 : bc = none := by
      rcases h1 with h1 | h1
      · rw [← h1]; exact hr
      · exact h1
    have := ha hr; have := hb h2; simp only; omega
  · by_cases h2 : ac = none
    · subst h2
      simp only [h1, ↓reduceIte] at h
      simp at h
      subst h
      exact absurd (Or.inr hr) h1
    · simp only [h1, h2, ↓reduceIte] at h
      simp at h

-- tie: tests/math/proof/money.proof | units_of(const decimal &, int, const char *) | 8cff395c4634
/-- `units_of`: the minor units, or the throw of domain_error (`none`). -/
def unitsOf (u s digits : Int) : Option Int :=
  if digits ≥ s then some (u * 10 ^ (digits - s).toNat)
  else
    let p : Int := 10 ^ (s - digits).toNat
    let a := u.tdiv p                 -- rescale(digits, rounding::down)
    if a * p = u then some a else none -- !(a == amount): throw

/-- C-units: where the amount has no more digits than the currency its units are exact; where it has
more, units_of returns exactly when the digits past the currency's are zeros, and then the exact units. -/
theorem unitsOf_spec (u s digits : Int) :
    (digits ≥ s → unitsOf u s digits = some (u * 10 ^ (digits - s).toNat)) ∧
    (digits < s → ∀ m, unitsOf u s digits = some m ↔ m * 10 ^ (s - digits).toNat = u) := by
  constructor
  · intro h; simp [unitsOf, h]
  · intro h m
    have hp : (0 : Int) < 10 ^ (s - digits).toNat := Int.pow_pos (by decide)
    simp only [unitsOf, show ¬ digits ≥ s by omega, ↓reduceIte]
    constructor
    · intro hm
      split at hm
      · next he => cases hm; exact he
      · contradiction
    · intro hm
      have hd : u.tdiv (10 ^ (s - digits).toNat) = m := by
        rw [← hm, Int.mul_tdiv_cancel _ (Int.ne_of_gt hp)]
      rw [hd, ite_eq_left hm]

-- tie: tests/math/proof/money.proof | minor_units() const | 8590e6960cec
/-- `minor_units`: the units where int64_t holds them, else the throw (`none`). -/
def minorUnits (u s digits : Int) : Option Int :=
  match unitsOf u s digits with
  | none => none
  | some m => if -9223372036854775808 ≤ m ∧ m ≤ 9223372036854775807 then some m else none

/-- C-units: minor_units returns exactly the units units_of gives where int64_t holds them. -/
theorem minorUnits_spec (u s digits m : Int) :
    minorUnits u s digits = some m ↔
      unitsOf u s digits = some m ∧ -9223372036854775808 ≤ m ∧ m ≤ 9223372036854775807 := by
  unfold minorUnits
  split
  · next h => simp [h]
  · next k h =>
    simp only [h, Option.some.injEq]
    constructor
    · intro hm; split at hm
      · next hr => cases hm; exact ⟨rfl, hr⟩
      · contradiction
    · rintro ⟨rfl, hr⟩; simp [hr]

end Sgcl.Money
