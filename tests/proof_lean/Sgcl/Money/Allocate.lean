--------------------------------------------------------------------------------
-- SGCL: a C++20 application platform
-- Copyright (c) 2022-2026 Sebastian Nibisz
-- SPDX-License-Identifier: Apache-2.0
--------------------------------------------------------------------------------
import Sgcl.Basic
/-
Steps C-allocate and L-order of tests/math/proof/money.proof: `money::allocate` and `money::split`
(src/math/money.cpp) give parts that sum to the amount, for every amount, every count and every list of
ratios, each part its share's whole units or one more.

The model. `M` is the magnitude of the amount in minor units (`total` after the sign is set apart). The
ratios are decimals, not negative, with a sum above zero; brought to one scale `s` (the largest of
theirs) ratio i is `a i / 10^s` for a natural `a i`, and `sum` is `A / 10^s` with `A` the sum of the
`a i` (premise P-decimal: the decimal sum and product are exact). Then, for part i,
  share = whole * ratios[i]              is  M * a i / 10^s,
  q = share.div(sum, 0, rounding::down)  is  (M * a i) / A   (both not negative: cut towards zero),
  remainders[i] = share - q * sum        is  (M * a i) % A / 10^s,
so the units are `(M * a) / A` and the remainders order as `(M * a) % A` do. This reduction to one scale
is transcription: no kernel checks it against the C++. So are the sign set apart and given back to each part
(`negative`), and the order the sort gives: any permutation of `orderInit n` here (P-std: stable_sort permutes
its range); which permutation the comparator chooses (the largest remainder first, the earlier on a tie) is
not stated by these theorems.
-/
namespace Sgcl.Money

-- tie: tests/math/proof/money.proof | allocate(span<const decimal>) const | a56b2633d864
/-- `units[i]` before the units left over are given. -/
def quotas (M A : Nat) (as : List Nat) : List Nat := as.map (fun a => M * a / A)

-- tie: tests/math/proof/money.proof | allocate(span<const decimal>) const | a56b2633d864
/-- The numerators of `remainders[i]`. -/
def rems (M A : Nat) (as : List Nat) : List Nat := as.map (fun a => M * a % A)

theorem quota_identity (M A : Nat) (as : List Nat) :
    A * (quotas M A as).sum + (rems M A as).sum = M * as.sum := by
  induction as with
  | nil => simp [quotas, rems]
  | cons a as ih =>
    simp only [quotas, rems, List.map_cons, List.sum_cons] at ih ⊢
    have h := Nat.div_add_mod (M * a) A
    rw [Nat.mul_add, Nat.mul_add]
    omega

theorem rems_lt (M A : Nat) (hA : 0 < A) (as : List Nat) (hne : as ≠ []) :
    (rems M A as).sum < as.length * A := by
  induction as with
  | nil => exact absurd rfl hne
  | cons a as ih =>
    have h1 : M * a % A < A := Nat.mod_lt _ hA
    by_cases hnil : as = []
    · subst hnil; simp [rems]; omega
    · have := ih hnil
      simp only [rems, List.map_cons, List.sum_cons, List.length_cons] at this ⊢
      rw [Nat.add_mul]; omega

/-- C-allocate: `left = total - given` does not wrap and is below the count of parts: fewer units are
left over than there are parts. (`left.value_or(0)` is then `left`, and `size_t(k) < n` never ends the
loop that gives them.) The hypotheses are no premises but the body's own refusals: `as ≠ []` is what passes
`n == 0` (src/math/money.cpp line 238), `0 < as.sum` what passes `sum.sign() == 0` (line 248). -/
theorem left_lt (M : Nat) (as : List Nat) (hne : as ≠ []) (hA : 0 < as.sum) :
    (quotas M as.sum as).sum ≤ M ∧ M - (quotas M as.sum as).sum < as.length := by
  have hid := quota_identity M as.sum as
  have hlt := rems_lt M as.sum hA as hne
  rw [Nat.mul_comm M as.sum] at hid
  -- A * Q + R = A * M with R < n * A
  have hQ : (quotas M as.sum as).sum ≤ M := by
    apply Nat.le_of_mul_le_mul_left _ hA
    omega
  refine ⟨hQ, ?_⟩
  have h2 : as.sum * (M - (quotas M as.sum as).sum) = (rems M as.sum as).sum := by
    rw [Nat.mul_sub]; omega
  have h3 : as.sum * (M - (quotas M as.sum as).sum) < as.sum * as.length := by
    rw [h2, Nat.mul_comm as.sum as.length]; exact hlt
  exact Nat.lt_of_mul_lt_mul_left h3

-- tie: tests/math/proof/money.proof | allocate(span<const decimal>) const | a56b2633d864
/-- Line 279, one pass: `units[order[k]] += 1`. -/
def bump (units : List Nat) (i : Nat) : List Nat := units.set i (units.getD i 0 + 1)

-- tie: tests/math/proof/money.proof | allocate(span<const decimal>) const | a56b2633d864
/-- The loop over the order: the first `left` positions of `order` get one unit each. -/
def give (units : List Nat) (order : List Nat) (left : Nat) : List Nat :=
  (order.take left).foldl bump units

theorem bump_length (units : List Nat) (i : Nat) : (bump units i).length = units.length := by
  simp [bump]

theorem bump_sum (units : List Nat) (i : Nat) (hi : i < units.length) :
    (bump units i).sum = units.sum + 1 := by
  induction units generalizing i with
  | nil => simp at hi
  | cons u us ih =>
    cases i with
    | zero => simp [bump]; omega
    | succ i =>
      have := ih i (by simpa using hi)
      simp only [bump, List.set_cons_succ, List.sum_cons, List.getD_cons_succ] at this ⊢
      omega

theorem foldl_bump_sum (idx : List Nat) (units : List Nat) (h : ∀ i ∈ idx, i < units.length) :
    (idx.foldl bump units).sum = units.sum + idx.length := by
  induction idx generalizing units with
  | nil => simp
  | cons i idx ih =>
    have hi : i < units.length := h i (by simp)
    have := ih (bump units i) (fun j hj => by rw [bump_length]; exact h j (by simp [hj]))
    simp only [List.foldl_cons, List.length_cons]
    rw [this, bump_sum units i hi]; omega

-- tie: tests/math/proof/money.proof | allocate(span<const decimal>) const | a56b2633d864
/-- The loop that fills the order: `order[i] = uint32_t(i)` for every i below n (n is at most 2^20, so uint32_t holds it:
the sizes' part 4 decides the conversion). -/
def orderInit (n : Nat) : List Nat := List.range n

/-- L-order: `order` is a permutation of what that loop wrote (premise P-std: stable_sort permutes its
range), so it holds n positions, and each `order[k]`, and each `a` and `b` the comparator reads, is below
n = remainders.size() = units.size(). -/
theorem order_lt (n : Nat) (order : List Nat) (hp : order.Perm (orderInit n)) :
    order.length = n ∧ ∀ i ∈ order, i < n := by
  unfold orderInit at hp
  exact ⟨by simpa using hp.length_eq, fun i hi => List.mem_range.mp (hp.mem_iff.mp hi)⟩

/-- C-allocate: the parts sum to the amount, whatever order the sort gives. `hne` and `hA` are the body's own
refusals, as for `left_lt` (money.cpp lines 238 and 248); `hp` is what the sort leaves (P-std: stable_sort
permutes its range). -/
theorem allocate_sum (M : Nat) (as : List Nat) (order : List Nat)
    (hne : as ≠ []) (hA : 0 < as.sum) (hp : order.Perm (orderInit as.length)) :
    (give (quotas M as.sum as) order (M - (quotas M as.sum as).sum)).sum = M := by
  have ⟨hQ, hL⟩ := left_lt M as hne hA
  have hlen : order.length = as.length := (order_lt _ order hp).1
  have hql : (quotas M as.sum as).length = as.length := by simp [quotas]
  have hidx : ∀ i ∈ order.take (M - (quotas M as.sum as).sum), i < (quotas M as.sum as).length := by
    intro i hi
    rw [hql]; exact (order_lt _ order hp).2 i (List.mem_of_mem_take hi)
  unfold give
  rw [foldl_bump_sum _ _ hidx, List.length_take]
  omega

theorem bump_getD (units : List Nat) (i j : Nat) (hi : i < units.length) :
    (bump units i).getD j 0 = if j = i then units.getD i 0 + 1 else units.getD j 0 := by
  unfold bump
  by_cases h : j = i
  · subst h; simp [List.getD_eq_getElem?_getD, hi]
  · have h' : i ≠ j := fun e => h e.symm
    simp [List.getD_eq_getElem?_getD, h, h']

theorem foldl_bump_getD (idx : List Nat) (hnd : idx.Nodup) (units : List Nat)
    (h : ∀ i ∈ idx, i < units.length) (j : Nat) :
    (idx.foldl bump units).getD j 0 = units.getD j 0 + (if j ∈ idx then 1 else 0) := by
  induction idx generalizing units with
  | nil => simp
  | cons i idx ih =>
    have hi : i < units.length := h i (by simp)
    have hni : i ∉ idx := (List.nodup_cons.mp hnd).1
    have := ih (List.nodup_cons.mp hnd).2 (bump units i)
      (fun k hk => by rw [bump_length]; exact h k (by simp [hk]))
    simp only [List.foldl_cons]
    rw [this, bump_getD units i j hi]
    by_cases hj : j = i
    · subst hj; simp [hni]
    · simp [hj]

/-- C-allocate: each part is the whole units of its share, or one more; the parts that get one more are
the first `left` of the order the sort gives (premise P-std: a permutation, so no part twice). -/
theorem allocate_parts (M : Nat) (as : List Nat) (order : List Nat)
    (hp : order.Perm (orderInit as.length)) (j : Nat) :
    (give (quotas M as.sum as) order (M - (quotas M as.sum as).sum)).getD j 0
      = (quotas M as.sum as).getD j 0
        + (if j ∈ order.take (M - (quotas M as.sum as).sum) then 1 else 0) := by
  have hnd : order.Nodup := (show order.Perm (List.range as.length) from hp).nodup_iff.mpr List.nodup_range
  have hql : (quotas M as.sum as).length = as.length := by simp [quotas]
  unfold give
  apply foldl_bump_getD
  · exact hnd.sublist (List.take_sublist _ _)
  · intro i hi; rw [hql]; exact (order_lt _ order hp).2 i (List.mem_of_mem_take hi)

-- tie: tests/math/proof/money.proof | split(size_t) const | cdd265f1ca1a
/-- `money::split`: part i is `total / count`, one more for the first `total % count`. -/
def splitParts (M n : Nat) : List Nat := (List.range n).map (fun i => if i < M % n then M / n + 1 else M / n)

theorem split_sum_aux (e l n : Nat) :
    ((List.range n).map (fun i => if i < l then e + 1 else e)).sum = n * e + min l n := by
  induction n with
  | zero => simp
  | succ n ih =>
    rw [List.range_succ, List.map_append, List.sum_append, ih]
    simp only [List.map_cons, List.map_nil, List.sum_cons, List.sum_nil, Nat.add_mul]
    split <;> omega

/-- C-allocate, split: the parts sum to the amount. `hn` is the body's own refusal of `parts == 0`
(src/math/money.cpp line 293). -/
theorem split_sum (M n : Nat) (hn : 0 < n) : (splitParts M n).sum = M := by
  unfold splitParts
  rw [split_sum_aux (M / n) (M % n) n]
  have := Nat.div_add_mod M n
  have := Nat.mod_lt M hn
  rw [Nat.mul_comm] at *
  omega

end Sgcl.Money
