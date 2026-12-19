--------------------------------------------------------------------------------
-- SGCL: a C++20 application platform
-- Copyright (c) 2022-2026 Sebastian Nibisz
-- SPDX-License-Identifier: Apache-2.0
--------------------------------------------------------------------------------
import Sgcl.Basic
/-
The models of `decimal::to_string` (the lambda `write` of src/math/decimal.cpp, as premise P-decimal words
it), `money::to_string` and `format_value` of money (src/math/money.cpp), for steps C-field and L-field of
tests/math/proof/money.proof.

What stands for what (the transcription no kernel checks; DESIGN 1546):
  * `D` is `detail::decimal_text(a.unscaled(), room, big)`: the digits of the magnitude of the unscaled
    part (P-decimal), a text of any length;
  * `negative` is `a.sign() < 0`, `zero` is `a.sign() == 0`, `scale` is `a.scale()`, an int32_t (P-decimal);
  * the currency is `none` (`!m._currency`) or its digits with the three letters of its code
    (`cldr::CurrencyAccess::text`, P-currency);
  * a rescale up to the currency's digits appends that many zeros to the digits, none to a zero
    (P-decimal);
  * `out.put(text)` appends, `out.fill('0', k)` appends k zeros, `digits.substr(from, len)` is `substrL`,
    `(D.drop from).take len` with the proof that its position is at most the size (substr clamps the length);
  * `txt::detail::pad_with(out, fill, k)` appends the fill `k` times (P-pad): the fill is one code point,
    one `Char` of the text here;
  * `spec.width` is an unsigned, a natural number here; `spec.align` 0 is `'\x00'`.
Two forms of format_value: `formatValue` over natural numbers, which the theorems of Field.lean read, and
`formatValueC`, the body line by line with every size_t sum and difference, the int64_t difference and
negation and each conversion of an int64_t to size_t asking for its proof (the form that elaborates: L-field);
`formatValueC_eq` says they give the same text. Each model carries the tie of the body it stands for, directly
above it (DESIGN 1546, round 1).
-/
namespace Sgcl.Money

-- untied: decimal::to_string's text, a body of another class (P-decimal)
/-- `decimal::to_string`'s `write`. -/
def decToString (D : List Char) (negative zero : Bool) (scale : Int) : List Char :=
  (if negative then ['-'] else []) ++
    (if scale ≤ 0 then D ++ (if zero then [] else List.replicate (-scale).toNat '0')
     else if scale.toNat ≥ D.length then ['0', '.'] ++ List.replicate (scale.toNat - D.length) '0' ++ D
     else D.take (D.length - scale.toNat) ++ ['.'] ++ D.drop (D.length - scale.toNat))

-- tie: tests/math/proof/money.proof | to_string() const | fcc6e9ab25d6
/-- `money::to_string`. -/
def moneyToString (D : List Char) (negative zero : Bool) (scale : Int) (cur : Option (Nat × List Char)) :
    List Char :=
  match cur with
  | none => decToString D negative zero scale
  | some (d, code) =>
    (if scale < d then
        decToString (if zero then D else D ++ List.replicate ((d : Int) - scale).toNat '0') negative zero d
      else decToString D negative zero scale) ++ [' '] ++ code

-- tie: tests/math/proof/money.proof | friend format_value(txt::format_sink &, const SELF &, const txt::format_spec &) | 37699ce4b8e6
/-- The lambda `run(from, to)` of format_value: the digits from..to of the written ones. -/
def run (D : List Char) (from_ to : Nat) : List Char :=
  (if from_ < D.length then (D.drop from_).take (to - from_) else []) ++
    (if to > D.length then List.replicate (to - max from_ D.length) '0' else [])

-- tie: tests/math/proof/money.proof | friend format_value(txt::format_sink &, const SELF &, const txt::format_spec &) | 37699ce4b8e6
/-- format_value without its field: the sign, the three shapes, the code. -/
def formatBody (D : List Char) (negative zero : Bool) (scale : Int) (cur : Option (Nat × List Char)) :
    List Char :=
  let under : Bool := match cur with | none => false | some (d, _) => decide (scale < d)
  let zeros : Nat := if under then (if zero then 0 else (((cur.map (·.1)).getD 0 : Nat) - scale).toNat) else 0
  let scale' : Int := if under then ((cur.map (·.1)).getD 0 : Nat) else scale
  let n := D.length + zeros
  let places : Nat := if scale' > 0 then scale'.toNat else 0
  (if negative then ['-'] else []) ++
    (if scale' ≤ 0 then run D 0 n ++ (if !zero then List.replicate (-scale').toNat '0' else [])
     else if places ≥ n then ['0', '.'] ++ List.replicate (places - n) '0' ++ run D 0 n
     else run D 0 (n - places) ++ ['.'] ++ run D (n - places) n) ++
    (match cur with | none => [] | some (_, code) => [' '] ++ code)

-- tie: tests/math/proof/money.proof | friend format_value(txt::format_sink &, const SELF &, const txt::format_spec &) | 37699ce4b8e6
/-- format_value's `length`, as the code computes it. -/
def formatLength (L : Nat) (negative zero : Bool) (scale : Int) (cur : Option (Nat × List Char)) : Nat :=
  let under : Bool := match cur with | none => false | some (d, _) => decide (scale < d)
  let zeros : Nat := if under then (if zero then 0 else (((cur.map (·.1)).getD 0 : Nat) - scale).toNat) else 0
  let scale' : Int := if under then ((cur.map (·.1)).getD 0 : Nat) else scale
  let n := L + zeros
  let places : Nat := if scale' > 0 then scale'.toNat else 0
  let body := if scale' ≤ 0 then n + (if zero then 0 else (-scale').toNat)
              else if places ≥ n then places + 2 else n + 1
  (if negative then 1 else 0) + body + (if cur.isSome then 4 else 0)

-- tie: tests/math/proof/money.proof | friend format_value(txt::format_sink &, const SELF &, const txt::format_spec &) | 37699ce4b8e6
/-- format_value: the body in its field, the fill one code point. -/
def formatValue (D : List Char) (negative zero : Bool) (scale : Int) (cur : Option (Nat × List Char))
    (width : Nat) (align : Char) (fill : Char) : List Char :=
  let length := formatLength D.length negative zero scale cur
  let pad := if width > length then width - length else 0
  let how := if align = '\x00' then '>' else align
  let before := if how = '>' then pad else if how = '^' then pad / 2 else 0
  List.replicate before fill ++ formatBody D negative zero scale cur ++ List.replicate (pad - before) fill

-- untied: string_view::substr, a call into the standard library; its throw is the hypothesis
/-- `digits.substr(pos, len)` where pos is at most the size (std::string_view::substr throws otherwise; the
length is clamped to what is left). -/
def substrL (D : List Char) (pos len : Nat) (_h : pos ≤ D.length) : List Char := (D.drop pos).take len

-- tie: tests/math/proof/money.proof | friend format_value(txt::format_sink &, const SELF &, const txt::format_spec &) | 37699ce4b8e6
/-- The lambda `run(from, to)` as the code writes it: `to - from` and `to - max(from, digits.size())` ask
for their proofs, and so does the position of `digits.substr(from, to - from)` (the `if` before it gives it);
every call gives from ≤ to. -/
def runC (D : List Char) (from_ to : Nat) (h : from_ ≤ to) : List Char :=
  (if hf : from_ < D.length then substrL D from_ (sub to from_ h) (by omega) else []) ++
    (if h2 : to > D.length then List.replicate (sub to (max from_ D.length) (by omega)) '0' else [])

theorem runC_eq (D : List Char) (from_ to : Nat) (h : from_ ≤ to) : runC D from_ to h = run D from_ to := by
  unfold runC run substrL; simp only [sub_eq, dite_eq_ite]

-- tie: tests/math/proof/money.proof | friend format_value(txt::format_sink &, const SELF &, const txt::format_spec &) | 37699ce4b8e6
/-- `format_value(out, m, spec)` line by line: every size_t sum and difference asks for its proof, and so do
the int64_t difference `int64_t(m._currency.digits()) - scale`, the negation `-scale` and each conversion of an
int64_t to size_t (`size_t(...)` of the zeros, the places and `-scale`: the value not below zero). The
hypotheses are premises: the digits' text lies in memory, below 2^56 bytes (P-target); the scale is an int32_t
(P-decimal); a currency's digits are 0 to 4 (P-currency). It also proves the bounds money.sizes takes from
L-field: zeros ≤ 2^31 + 4, places ≤ 2^31 - 1, before ≤ pad. -/
def formatValueC (D : List Char) (negative zero : Bool) (scale0 : Int) (cur : Option (Nat × List Char))
    (width : Nat) (align fill : Char)
    (hL : D.length < 72057594037927936) (hs : -2147483648 ≤ scale0 ∧ scale0 ≤ 2147483647)
    (hd : (cur.map (·.1)).getD 0 ≤ 4) : List Char :=
  -- int64_t scale = a.scale(); size_t zeros = 0;
  -- if (m._currency && scale < m._currency.digits()) {
  --     zeros = zero ? 0 : size_t(int64_t(m._currency.digits()) - scale); scale = m._currency.digits(); }
  let cd : Nat := (cur.map (·.1)).getD 0
  let under : Bool := cur.isSome && decide (scale0 < cd)
  let zeros : Nat :=
    if hu : under then
      (if zero then 0
       else toSize (subI cd scale0 (by omega)) (by simp only [under, Bool.and_eq_true, decide_eq_true_eq] at hu; simp only [subI_eq]; omega))
    else 0
  have hz : zeros ≤ 2147483652 := by
    simp only [zeros]; split
    · split
      · omega
      · simp only [toSize_eq, subI_eq]; omega
    · omega
  let scale : Int := if under then cd else scale0
  have hsc : -2147483648 ≤ scale ∧ scale ≤ 2147483647 := by
    simp only [scale]; split <;> omega
  -- const size_t n = digits.size() + zeros;
  let n := add D.length zeros (by omega)
  have hn : n < 72057594037927936 + 2147483653 := by simp only [n, add_eq]; omega
  -- const size_t places = scale > 0 ? size_t(scale) : 0;
  let places : Nat := if hpos : scale > 0 then toSize scale (by omega) else 0
  have hp : places ≤ 2147483647 := by simp only [places]; split <;> (try simp only [toSize_eq]) <;> omega
  -- body = scale <= 0 ? n + (zero ? 0 : size_t(-scale)) : places >= n ? places + 2 : n + 1;
  let body : Nat :=
    if hneg : scale ≤ 0 then
      add n (if zero then 0 else toSize (negI scale (by omega)) (by simp only [negI_eq]; omega))
        (by split <;> (try simp only [toSize_eq, negI_eq]) <;> omega)
    else if places ≥ n then add places 2 (by omega) else add n 1 (by omega)
  have hb : body < 72057594037927936 + 4294967302 := by
    simp only [body]; split
    · simp only [add_eq]; split <;> (try simp only [toSize_eq, negI_eq]) <;> omega
    · split <;> simp only [add_eq] <;> omega
  -- length = size_t(a.sign() < 0) + body + (m._currency ? 4 : 0);
  let length : Nat :=
    add (add (if negative then 1 else 0) body (by split <;> omega)) (if cur.isSome then 4 else 0)
      (by simp only [add_eq]; split <;> split <;> omega)
  -- pad = spec.width > length ? spec.width - length : 0; before = right ? pad : center ? pad / 2 : 0;
  let pad : Nat := if h : width > length then sub width length (by omega) else 0
  let how : Char := if align = '\x00' then '>' else align
  let before : Nat := if how = '>' then pad else if how = '^' then pad / 2 else 0
  have hbp : before ≤ pad := by simp only [before]; split <;> (try split) <;> omega
  List.replicate before fill ++
    ((if negative then ['-'] else []) ++
      (if h : scale ≤ 0 then
         runC D 0 n (by omega) ++
           (if !zero then List.replicate (toSize (negI scale (by omega)) (by simp only [negI_eq]; omega)) '0' else [])
       else if h2 : places ≥ n then ['0', '.'] ++ List.replicate (sub places n h2) '0' ++ runC D 0 n (by omega)
       else runC D 0 (sub n places (by omega)) (by omega) ++ ['.']
              ++ runC D (sub n places (by omega)) n (by simp only [sub_eq]; omega)) ++
      (match cur with | none => [] | some (_, code) => [' '] ++ code)) ++
    List.replicate (sub pad before hbp) fill

end Sgcl.Money
