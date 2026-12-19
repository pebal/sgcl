--------------------------------------------------------------------------------
-- SGCL: a C++20 application platform
-- Copyright (c) 2022-2026 Sebastian Nibisz
-- SPDX-License-Identifier: Apache-2.0
--------------------------------------------------------------------------------
import Sgcl.Digits
/-
The estimate of a magnitude's decimal digits from its bit length (DESIGN 1574, fix round 1, step C-estimate of
tests/math/proof/decimal.proof): `detail::decimal_digit_estimate` (src/math/decimal.cpp), which `decimal_digits` of a
big_integer past 128 bits takes and raises by tens to the count. Before the fix the estimate was a double's
product less 10^-6, one too many at 28851004951 bits where the compiler contracts the product and the subtraction
into one rounding (arm64's fused multiply-add) and at 69137221244 where they round apart.

What stands for what (the transcription no kernel checks; DESIGN 1546):
  * `decimal_digit_estimate(bits)` is `estimate bits`: `(unsigned __int128)(bits - 1) * 1936274u / 6432163u` is the
    whole product and quotient of natural numbers for bits >= 1 (the caller's bits is at least 129), since
    (2^64 - 1)·1936274 lies below 2^128 (`estimate_fits`), and `size_t(…) + 1` adds one to a quotient below 2^64.
  * A magnitude of `bits` bits is a number a with 2^(bits - 1) <= a (P-big's bit_length); its count of decimal
    digits is `ndigits a` (Sgcl.Digits), the count `decimal_digits` returns.
-/
namespace Sgcl.Decimal

-- tie: tests/math/proof/decimal.proof | decimal_digit_estimate(uint64_t) | f81967548e4a
/-- `decimal_digit_estimate(bits)`: floor((bits - 1)·1936274/6432163) + 1. -/
def estimate (bits : Nat) : Nat := (bits - 1) * 1936274 / 6432163 + 1

/-- The fraction's one fact: 10^1936274 is at most 2^6432163, so 1936274/6432163 is at most log10 2. Each power
    is written as powers of at most 256, the largest the elaborator evaluates, before the kernel decides it. -/
theorem ratio_bound : 10 ^ 1936274 ≤ 2 ^ 6432163 := by
  rw [show (1936274 : Nat) = 256 * 7563 + 146 from rfl, Nat.pow_add, Nat.pow_mul,
    show (7563 : Nat) = 256 * 29 + 139 from rfl, Nat.pow_add, Nat.pow_mul]
  rw [show (6432163 : Nat) = 256 * 25125 + 163 from rfl, Nat.pow_add, Nat.pow_mul,
    show (25125 : Nat) = 256 * 98 + 37 from rfl, Nat.pow_add, Nat.pow_mul]
  decide

/-- The product of the body never wraps its 128 bits. -/
theorem estimate_fits : (18446744073709551615 : Nat) * 1936274 < 2 ^ 128 := by decide

/-- Where 10^p is at most 2^q, ten to n·p/q is at most 2^n, for every n. -/
theorem pow_div_le (n p q : Nat) (hq : q ≠ 0) (h : 10 ^ p ≤ 2 ^ q) : 10 ^ (n * p / q) ≤ 2 ^ n := by
  have hk : n * p / q * q ≤ n * p := Nat.div_mul_le_self _ _
  have s1 : 10 ^ (n * p / q * q) ≤ 10 ^ (n * p) := Nat.pow_le_pow_right (by decide) hk
  have s2 : (10 ^ p) ^ n ≤ (2 ^ q) ^ n := Nat.pow_le_pow_left h n
  have e1 : (10 ^ (n * p / q)) ^ q = 10 ^ (n * p / q * q) := by rw [← Nat.pow_mul]
  have e2 : 10 ^ (n * p) = (10 ^ p) ^ n := by rw [Nat.mul_comm, Nat.pow_mul]
  have e3 : (2 ^ q) ^ n = (2 ^ n) ^ q := by rw [← Nat.pow_mul, ← Nat.pow_mul, Nat.mul_comm]
  have h1 : (10 ^ (n * p / q)) ^ q ≤ (2 ^ n) ^ q := by
    rw [e1, ← e3]
    rw [e2] at s1
    exact Nat.le_trans s1 s2
  exact (Nat.pow_le_pow_iff_left hq).mp h1

/-- Ten to the estimate less one is at most 2^n, for every n. -/
theorem pow_estimate_le (n : Nat) : 10 ^ (n * 1936274 / 6432163) ≤ 2 ^ n :=
  pow_div_le n 1936274 6432163 (by decide) ratio_bound

/-- A number at least 10^k has more than k decimal digits. -/
theorem lt_ndigits_of_pow_le (k a : Nat) (h : 10 ^ k ≤ a) : k < ndigits a := by
  induction k generalizing a with
  | zero =>
    rw [ndigits]
    split <;> omega
  | succ k ih =>
    have hp : 0 < 10 ^ k := Nat.pow_pos (by decide)
    have hs : 10 ^ (k + 1) = 10 ^ k * 10 := Nat.pow_succ 10 k
    have ha : 10 ≤ a := by omega
    have hd : 10 ^ k ≤ a / 10 := (Nat.le_div_iff_mul_le (by decide)).mpr (by omega)
    have := ih (a / 10) hd
    rw [ndigits]
    simp only [show ¬ a < 10 by omega, ite_false]
    omega

/-- The estimate is never above the count of decimal digits of a magnitude of `bits` bits, for every bit length:
    `decimal_digits`' loop, which only raises it by tens while 10^d is at most the magnitude, ends at the count. -/
theorem estimate_le_ndigits (bits a : Nat) (h : 2 ^ (bits - 1) ≤ a) : estimate bits ≤ ndigits a := by
  have h1 := pow_estimate_le (bits - 1)
  have h2 := lt_ndigits_of_pow_le ((bits - 1) * 1936274 / 6432163) a (Nat.le_trans h1 h)
  unfold estimate
  omega

end Sgcl.Decimal
