--------------------------------------------------------------------------------
-- SGCL: a C++20 application platform
-- Copyright (c) 2022-2026 Sebastian Nibisz
-- SPDX-License-Identifier: Apache-2.0
--------------------------------------------------------------------------------
import Sgcl.Basic
/-
The model of `money::_parse(string_view)` (src/math/money.cpp), statement by statement. Steps L-scan,
L-first, L-offset and the first sentence of L-written of tests/math/proof/money.proof are the fact that
`parse` below elaborates: every index, every difference and every sum of sizes carries its proof, so the
proof file cites the definition itself (`checked lean Sgcl.Money.parse`).

What stands for what (the transcription no kernel checks; DESIGN 1546):
  * `t : Bytes` is the view; `t[i]` is `t[i]` and asks for `i < t.size`; `sub`, `add` are size_t's - and +;
    `++i` is `add i 1`.
  * A `while` or `for` loop is a function that calls itself with the loop's variables, its result carrying
    what the loop's exit gives; an early `return fail(r, at)` is the value `.fail r at`; `a && b` and
    `a || b` are `&&` and `||` of Bool, the right side read only where the left does not decide.
  * `string_view::find(' ')` is `findSpace` (P-std: npos or a position below size()); `t.substr(pos, n)` is
    `substr`, which asks for `pos ≤ t.size` (the C++ throws otherwise, and the function is noexcept).
  * `cldr::CurrencyAccess::parse` and `detail::DecimalAccess::parse` are the two fields of `Env`: what they
    answer is a premise of money's proof. The decimal's error offset lies in the text it was given or at its
    end (P-decimal), which the field's type states; the currency's digits are 0 to 4 (P-currency), which the
    model asks for where it uses them (the other branch is no path of the code).
  * `letter(c)` and the digit tests compare a byte; C++'s `char` may be signed, and a byte of 128 or more is
    then negative: it lies outside every range tested either way, so a byte stands for it.
-/
namespace Sgcl.Money

inductive Reason where
  | empty | no_digits | invalid_digit | currency | too_long | too_long_written
  deriving DecidableEq, Repr

/-- What `_parse` returns: the failure with its byte, or the amount as decimal's parse gave it with the
code's three bytes. -/
inductive Outcome (D : Type) where
  | fail (r : Reason) (at_ : Nat)
  | ok (amount : D) (code : Bytes)
  deriving Repr

structure Env (D : Type) where
  /-- `cldr::CurrencyAccess::parse(text)`: the currency's digits, or none where it refuses (P-currency). -/
  currency : Bytes → Option Nat
  /-- `detail::DecimalAccess::parse(text)`: the decimal, or the error's offset, which lies in the text or
  at its end (P-decimal). -/
  decimal : (b : Bytes) → Except { o : Nat // o ≤ b.size } D

-- tie: tests/math/proof/money.proof | _parse(string_view) | 2c5e7ee44d62
def isLetter (c : UInt8) : Bool := (65 ≤ c && c ≤ 90) || (97 ≤ c && c ≤ 122)
-- tie: tests/math/proof/money.proof | _parse(string_view) | 2c5e7ee44d62
def isDigit (c : UInt8) : Bool := 48 ≤ c && c ≤ 57

-- untied: the statements' reading of `t[k]`, no body
/-- The byte at `k`, 0 past the end: the statements' reading of `t[k]`, which needs no proof of its place. -/
def byteAt (t : Bytes) (k : Nat) : UInt8 := if h : k < t.size then t[k] else 0

theorem byteAt_eq (t : Bytes) (k : Nat) (h : k < t.size) : byteAt t k = t[k] := by simp [byteAt, h]

-- untied: string_view::find, a call into the standard library (P-std)
/-- `t.find(' ')` from `i`: the first position of a space at or after `i`, below the size. -/
def findSpace (t : Bytes) (i : Nat) : Option { j : Nat // j < t.size } :=
  if h : i < t.size then
    if t[i] = 32 then some ⟨i, h⟩ else findSpace t (i + 1)
  else none
termination_by t.size - i

-- tie: tests/math/proof/money.proof | _parse(string_view) | 2c5e7ee44d62
/-- `while (i < e && t[i] >= '0' && t[i] <= '9') ++i;` -/
def digitsLoop (t : Bytes) (hs : t.size ≤ 1024) (e : Nat) (he : e ≤ t.size) (i : Nat) (hi : i ≤ e) :
    { j : Nat // i ≤ j ∧ j ≤ e ∧ ∀ k, i ≤ k → k < j → isDigit (byteAt t k) = true } :=
  if h : i < e then
    if hd : isDigit t[i] then
      match digitsLoop t hs e he (add i 1 (by omega)) (by simp only [add_eq]; omega) with
      | ⟨j, r1, r2, r3⟩ =>
        ⟨j, by
          simp only [add_eq] at r1 r3
          refine ⟨by omega, r2, fun k hk1 hk2 => ?_⟩
          by_cases hk : k = i
          · subst hk; rw [byteAt_eq t k (by omega)]; exact hd
          · exact r3 k (by omega) hk2⟩
    else ⟨i, by omega, by omega, fun k hk1 hk2 => by omega⟩
  else ⟨i, by omega, by omega, fun k hk1 hk2 => by omega⟩
termination_by e - i
decreasing_by all_goals (simp only [add_eq]; omega)

-- tie: tests/math/proof/money.proof | _parse(string_view) | 2c5e7ee44d62
/-- `while (first + 1 < whole_end && t[first] == '0') ++first;` (step L-first). -/
def firstLoop (t : Bytes) (hs : t.size ≤ 1024) (wholeEnd : Nat) (hw : wholeEnd ≤ t.size) (first : Nat)
    (hf : first < wholeEnd) : { f : Nat // first ≤ f ∧ f < wholeEnd } :=
  if h : add first 1 (by omega) < wholeEnd then
    if t[first] = 48 then
      let r := firstLoop t hs wholeEnd hw (add first 1 (by omega)) h
      ⟨r.1, by have := r.2; simp only [add_eq] at this; omega⟩
    else ⟨first, by omega⟩
  else ⟨first, by omega⟩
termination_by wholeEnd - first
decreasing_by all_goals (simp only [add_eq] at *; omega)

-- tie: tests/math/proof/money.proof | _parse(string_view) | 2c5e7ee44d62
/-- `for (size_t k = whole_end + 1; !nonzero && k < amount_end; ++k) nonzero = t[k] != '0';` from `k`,
entered with `nonzero` false: whether a byte of [k, amount_end) is not '0'. -/
def fractionNonzero (t : Bytes) (hs : t.size ≤ 1024) (amountEnd : Nat) (he : amountEnd ≤ t.size) (k : Nat) :
    Bool :=
  if h : k < amountEnd then
    if t[k] ≠ 48 then true else fractionNonzero t hs amountEnd he (add k 1 (by omega))
  else false
termination_by amountEnd - k
decreasing_by all_goals (simp only [add_eq]; omega)

-- untied: string_view::substr, a call into the standard library; its throw is the hypothesis
/-- `t.substr(pos, n)`, which throws for `pos > size()`: asked for `pos ≤ size`. -/
def substr (t : Bytes) (pos n : Nat) (_h : pos ≤ t.size) : Bytes := t.extract pos (pos + n)

theorem substr_size (t : Bytes) (pos n : Nat) (h : pos ≤ t.size) (hn : pos + n ≤ t.size) :
    (substr t pos n h).size = n := by
  simp only [substr, Array.size_extract]; omega

/-- The positions the scan of the amount leaves. -/
structure Scan (t : Bytes) (amountAt amountEnd : Nat) where
  digitsAt : Nat
  wholeEnd : Nat
  fraction : Nat
  h1 : amountAt ≤ digitsAt
  h2 : digitsAt < wholeEnd
  h3 : wholeEnd ≤ amountEnd
  h4 : fraction ≤ amountEnd
  /-- the whole part's bytes are digits -/
  h5 : ∀ k, digitsAt ≤ k → k < wholeEnd → isDigit (byteAt t k) = true
  /-- no point: the whole part ends the amount -/
  h6 : fraction = 0 → wholeEnd = amountEnd
  /-- a point: the fraction's digits run from after it to the amount's end -/
  h7 : fraction ≠ 0 → wholeEnd + 1 + fraction = amountEnd ∧
    ∀ k, wholeEnd + 1 ≤ k → k < amountEnd → isDigit (byteAt t k) = true

variable {D : Type}

-- tie: tests/math/proof/money.proof | _parse(string_view) | 2c5e7ee44d62
/-- The count `written` of the body, with the two loops in front of it: what the text's value takes as to_string
writes it, counted from the positions of the scan (DESIGN 952). -/
def writtenAt (t : Bytes) (hs : t.size ≤ 1024) (amountAt amountEnd : Nat) (he : amountEnd ≤ t.size)
    (s : Scan t amountAt amountEnd) (currencyDigits : Nat) (hd : currencyDigits ≤ 4) : Nat :=
  let first := firstLoop t hs s.wholeEnd (by have := s.h3; omega) s.digitsAt s.h2
  have hfirst := first.2
  let nonzero : Bool :=
    t[first.1]'(by have := s.h3; omega) ≠ 48
      || fractionNonzero t hs amountEnd he (add s.wholeEnd 1 (by have := s.h3; omega))
  let scale : Nat := if s.fraction > currencyDigits then s.fraction else currencyDigits
  have hscale : scale ≤ 1024 := by
    have := s.h4; simp only [scale]; split <;> omega
  add (add (add (if nonzero && decide (s.digitsAt > amountAt) then 1 else 0)
                (sub s.wholeEnd first.1 (by omega)) (by have := s.h3; simp only [sub_eq]; split <;> omega))
           (if scale ≠ 0 then add 1 scale (by omega) else 0)
           (by have := s.h3; simp only [add_eq, sub_eq]; split <;> split <;> omega))
      4 (by have := s.h3; simp only [add_eq, sub_eq]; split <;> split <;> omega)

-- tie: tests/math/proof/money.proof | _parse(string_view) | 2c5e7ee44d62
/-- The end of the body: the written length (DESIGN 952), decimal's parse, the result. -/
def finish (env : Env D) (t : Bytes) (hs : t.size ≤ 1024) (codeAt amountAt amountEnd : Nat)
    (hc : codeAt ≤ t.size) (hae : amountAt ≤ amountEnd) (he : amountEnd ≤ t.size)
    (s : Scan t amountAt amountEnd) : Outcome D :=
  let code := substr t codeAt 3 hc
  match env.currency code with
  | none => .fail .currency codeAt
  | some currencyDigits =>
    if hd : currencyDigits ≤ 4 then
      let added : Nat :=
        if h : s.fraction ≥ currencyDigits then 0
        else if s.fraction ≠ 0 then sub currencyDigits s.fraction (by omega)
        else add currencyDigits 1 (by omega)
      have hadd : added ≤ 5 := by
        simp only [added]; split
        · omega
        · split <;> simp <;> omega
      let tooLong : Bool :=
        if add t.size added (by omega) > 1024 then
          writtenAt t hs amountAt amountEnd he s currencyDigits hd > 1024
        else false
      if tooLong then .fail .too_long_written amountEnd
      else
        let text := substr t amountAt (sub amountEnd amountAt hae) (by omega)
        have htext : text.size = amountEnd - amountAt := by
          simp only [text, sub_eq]; exact substr_size t _ _ _ (by omega)
        match env.decimal text with
        | .error offset =>
          .fail .invalid_digit (add amountAt offset.1 (by have := offset.2; omega))
        | .ok a => .ok a code
    else .fail .currency codeAt   -- outside P-currency (digits() is 0 to 4): no path of the code

-- tie: tests/math/proof/money.proof | _parse(string_view) | 2c5e7ee44d62
/-- The amount `-?digits(.digits)?` in [amount_at, amount_end), then the code after it. -/
def amount (env : Env D) (t : Bytes) (hs : t.size ≤ 1024) (codeAt amountAt amountEnd : Nat)
    (hc : codeAt ≤ t.size) (hae : amountAt ≤ amountEnd) (he : amountEnd ≤ t.size) : Outcome D :=
  -- size_t i = amount_at; if (i < amount_end && t[i] == '-') ++i;
  let i1 : { i : Nat // amountAt ≤ i ∧ i ≤ amountEnd } :=
    if h : amountAt < amountEnd then
      if t[amountAt] = 45 then ⟨add amountAt 1 (by omega), by simp; omega⟩ else ⟨amountAt, by omega⟩
    else ⟨amountAt, by omega⟩
  let digitsAt := i1.1
  have hi1 := i1.2
  let i2 := digitsLoop t hs amountEnd he digitsAt hi1.2
  have hi2 : digitsAt ≤ i2.1 ∧ i2.1 ≤ amountEnd := ⟨i2.2.1, i2.2.2.1⟩
  if hnd : i2.1 = digitsAt then
    .fail (if i2.1 = amountEnd then .no_digits else .invalid_digit) i2.1
  else
    let wholeEnd := i2.1
    -- the code after the amount: three letters to the end, then `finish`
    let tail (i fraction : Nat) (hfr : fraction ≤ amountEnd) (hz : fraction = 0 → wholeEnd = i)
        (hp : fraction ≠ 0 → wholeEnd + 1 + fraction = i ∧
          ∀ k, wholeEnd + 1 ≤ k → k < i → isDigit (byteAt t k) = true) : Outcome D :=
      if hi : i ≠ amountEnd then .fail .invalid_digit i
      else
        let codeBad : Bool :=
          if codeAt ≠ 0 then
            if h3 : sub t.size codeAt hc ≠ 3 then true
            else
              !isLetter (t[codeAt]'(by simp at h3; omega))
                || !isLetter (t[add codeAt 1 (by omega)]'(by simp at h3 ⊢; omega))
                || !isLetter (t[add codeAt 2 (by omega)]'(by simp at h3 ⊢; omega))
          else false
        if codeBad then .fail .currency codeAt
        else finish env t hs codeAt amountAt amountEnd hc hae he
          ⟨digitsAt, wholeEnd, fraction, hi1.1, by omega, by omega, hfr, i2.2.2.2,
           fun h => by have := hz h; omega,
           fun h => by have ⟨p1, p2⟩ := hp h; exact ⟨by omega, fun k a b => p2 k a (by omega)⟩⟩
    if hdot : wholeEnd < amountEnd then
      if t[wholeEnd] = 46 then
        let fractionAt := add wholeEnd 1 (by omega)
        let i3 := digitsLoop t hs amountEnd he fractionAt (by simp [fractionAt]; omega)
        have hi3 : fractionAt ≤ i3.1 ∧ i3.1 ≤ amountEnd := ⟨i3.2.1, i3.2.2.1⟩
        if hif : i3.1 = fractionAt then
          .fail (if i3.1 = amountEnd then .no_digits else .invalid_digit) i3.1
        else tail i3.1 (sub i3.1 fractionAt hi3.1) (by simp; omega) (fun h => by simp at h; omega)
          (fun h => by
            have hd3 := i3.2.2.2
            simp only [sub_eq, fractionAt, add_eq] at h hi3 hd3 ⊢
            exact ⟨by omega, fun k a b => hd3 k a b⟩)
      else tail wholeEnd 0 (by omega) (fun _ => rfl) (fun h => absurd rfl h)
    else tail wholeEnd 0 (by omega) (fun _ => rfl) (fun h => absurd rfl h)

-- tie: tests/math/proof/money.proof | _parse(string_view) | 2c5e7ee44d62
/-- `money::_parse(string_view t)`. -/
def parse (env : Env D) (t : Bytes) : Outcome D :=
  if h1 : t.size > 1024 then .fail .too_long 1024
  else if h2 : t.size = 0 then .fail .empty 0
  else if isLetter t[0] then
    -- code_at = 0; amount_at = 4; amount_end = t.size();
    if h4 : t.size < 4 then .fail .currency 0
    else if !isLetter t[1] || !isLetter t[2] then .fail .currency 0
    else if t[3] ≠ 32 then .fail .currency 3
    else amount env t (by omega) 0 4 t.size (by omega) (by omega) (by omega)
  else
    match findSpace t 0 with
    | none => .fail .currency t.size
    | some sp =>
      amount env t (by omega) (add sp.1 1 (by have := sp.2; omega)) 0 sp.1
        (by have := sp.2; simp; omega) (by omega) (by have := sp.2; omega)

end Sgcl.Money
