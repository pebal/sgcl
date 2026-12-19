--------------------------------------------------------------------------------
-- SGCL: a C++20 application platform
-- Copyright (c) 2022-2026 Sebastian Nibisz
-- SPDX-License-Identifier: Apache-2.0
--------------------------------------------------------------------------------
import Sgcl
/-
The models of money run as a program, the Lean side of money's oracle (DESIGN 1546). It reads the lines of
tests/proof_lean/oracle/money_inputs.py and prints, for each, what the model of the member gives, in the form
tests/proof_lean/oracle/money.cpp prints what the member gives; tools/proof_lean.py compares the two whole.
The premises of money's proof that a run needs as values stand here as tables and small functions, each
named by its premise; a difference outside them is not seen:
  * P-currency: `currencyDigitsOfCode` (the eight codes of the inputs; CLDR's digits, 2 for a code it does
    not list), `envCurrency` (three ASCII letters in any case are a currency);
  * P-decimal: `decimalParse` (the amount's grammar, the unscaled part and the scale), the exact sum and
    product of decimals, Lean's `Nat.repr` for the digits `detail::decimal_text` gives;
  * P-std: `List.mergeSort` (stable) for std::stable_sort.
The message texts of parse's refusals are parse_error's (`reasonText`).
The same program reads the lines of tests/proof_lean/oracle/decimal_inputs.py (DESIGN 1574: `R`, `Q` and `E`,
decimal's round_div, round_div_pow10 and rescale by their models in Sgcl/Decimal/Round.lean), which
tests/proof_lean/oracle/decimal.cpp answers by the functions; a line of either set carries its own first word.
-/
open Sgcl Sgcl.Money

def upper (c : UInt8) : UInt8 := if 97 ≤ c ∧ c ≤ 122 then c - 32 else c

/-- P-currency: digits() of the codes of the inputs; 2 for a code CLDR does not list. -/
def currencyDigitsOfCode (code : String) : Nat :=
  if code = "JPY" then 0 else if code = "BHD" then 3 else if code = "CLF" then 4 else 2

def codeString (b : Bytes) : String := String.ofList (b.toList.map (fun c => Char.ofNat (upper c).toNat))

/-- P-currency: `cldr::CurrencyAccess::parse`: three ASCII letters in any case are a currency. -/
def envCurrency (b : Bytes) : Option Nat :=
  if b.size = 3 ∧ b.all isLetter then some (currencyDigitsOfCode (codeString b)) else none

/-- P-decimal: decimal's parse of `-?digits(.digits)?`, the unscaled part and the scale, or an offset in the
text (0: the grammar was checked before, so no input of the oracle reaches it). -/
def decimalParse (b : Bytes) : Except { o : Nat // o ≤ b.size } (Int × Nat) :=
  let l := b.toList
  let (neg, l) := match l with | 45 :: r => (true, r) | _ => (false, l)
  let whole := l.takeWhile isDigit
  let rest := l.dropWhile isDigit
  let frac := match rest with | 46 :: r => r | _ => []
  let okRest := match rest with | [] => true | 46 :: r => r.all isDigit && !r.isEmpty | _ => false
  if whole.isEmpty || !okRest then .error ⟨0, Nat.zero_le _⟩
  else
    let u := Sgcl.val ((whole ++ frac).map (fun c => c.toNat - 48))
    .ok ((if neg then -(u : Int) else u), frac.length)

def env : Env (Int × Nat) := { currency := envCurrency, decimal := decimalParse }

def hexOf (l : List Nat) : String :=
  let d (n : Nat) : Char := if n < 10 then Char.ofNat (48 + n) else Char.ofNat (87 + n)
  String.ofList (l.flatMap (fun b => [d (b / 16), d (b % 16)]))

/-- The UTF-8 bytes of a text of code points, as hex. -/
def utf8Hex (l : List Char) : Nat × String :=
  let b := (String.ofList l).toUTF8
  (b.size, hexOf (b.toList.map UInt8.toNat))

def unhex (s : String) : Bytes :=
  let v (c : Char) : Nat := if c.toNat ≤ 57 then c.toNat - 48 else c.toNat - 87
  let rec go : List Char → List UInt8
    | a :: b :: r => UInt8.ofNat (v a * 16 + v b) :: go r
    | _ => []
  (go s.toList).toArray

def reasonText : Reason → String
  | .empty => "empty text"
  | .no_digits => "no digits after the sign"
  | .invalid_digit => "not a digit in base 10"
  | .currency => "not a currency code of three letters"
  | .too_long => "text longer than 1024 bytes"
  | .too_long_written => "text longer than 1024 bytes as to_string writes it"

/-- A money of the lines: the unscaled part, the scale, the code ("-" is money()). -/
structure Mon where
  u : Int
  s : Int
  code : String

def monOf (u s code : String) : Mon :=
  if code = "-" then ⟨0, 0, "-"⟩ else ⟨u.toInt!, s.toInt!, code⟩

def Mon.cur (m : Mon) : Option (Nat × List Char) :=
  if m.code = "-" then none else some (currencyDigitsOfCode m.code, m.code.toList)

/-- P-currency: digits() of no currency is 2. -/
def Mon.digits (m : Mon) : Nat := if m.code = "-" then 2 else currencyDigitsOfCode m.code

def digitsText (u : Int) : List Char := (toString u.natAbs).toList

def showMon (u s : Int) (code : String) : String := s!"{u} {s} {code}"

def ratioOf (t : String) : Int × Int :=
  match t.splitOn ":" with
  | [u, s] => (u.toInt!, s.toInt!)
  | _ => (0, 0)

/-- A currency for `common`: the code's place in a list, none for "-". -/
def curOf (code : String) : Option Nat :=
  if code = "-" then none else some ((["JPY", "PLN", "BHD", "CLF", "CHF", "DKK", "HUF", "QQQ"].idxOf code))

def codeOfCur : Option Nat → String
  | none => "-"
  | some i => (["JPY", "PLN", "BHD", "CLF", "CHF", "DKK", "HUF", "QQQ"].getD i "?")

def showPlus (r : Except (Option Nat × Option Nat) M) : String :=
  match r with
  | .ok m => codeOfCur m.currency
  | .error _ => "throw invalid_argument"

/-- core's rounding by its name, as decimal.cpp reads it. -/
def modeOf : String → Sgcl.Decimal.Mode
  | "half_even" => .half_even
  | "half_up" => .half_up
  | "half_down" => .half_down
  | "up" => .up
  | "down" => .down
  | "ceiling" => .ceiling
  | "floor" => .floor
  | _ => .unnecessary

def runLine (f : List String) : String :=
  match f with
  | ["R", n, d, m, st] =>
    let sticky : Bool := decide (st = "1")
    if Sgcl.Decimal.roundDivThrows n.toInt! d.toInt! (modeOf m) sticky then "throw domain_error"
    else toString (Sgcl.Decimal.roundDiv n.toInt! d.toInt! (modeOf m) sticky)
  | ["Q", n, d, k, m] =>
    if Sgcl.Decimal.roundDivPow10Throws n.toInt! d.toInt! k.toNat! (modeOf m) then "throw domain_error"
    else toString (Sgcl.Decimal.roundDivPow10 n.toInt! d.toInt! k.toNat! (modeOf m))
  | ["E", u, sc, t, m] =>
    if Sgcl.Decimal.rescaleThrows u.toInt! sc.toInt! t.toInt! (modeOf m) then "throw domain_error"
    else toString (Sgcl.Decimal.rescale u.toInt! sc.toInt! t.toInt! (modeOf m)) ++ " " ++ toString t.toInt!
  | ["P", h] =>
    match parse env (unhex h) with
    | .fail r at_ =>
      -- the message's text built apart: a string inside an interpolated term is a form tools/proof_lean.py refuses
      let msg := reasonText r ++ " at byte " ++ toString at_
      s!"err {at_} {hexOf (msg.toList.map Char.toNat)}"
    | .ok (u, s) code => s!"ok {u} {s} {codeString code}"
  | ["S", u, s, code] =>
    let m := monOf u s code
    (utf8Hex (moneyToString (digitsText m.u) (decide (m.u < 0)) (decide (m.u = 0)) m.s m.cur)).2
  | ["F", u, s, code, w, a, fill] =>
    let m := monOf u s code
    let D := digitsText m.u
    if hL : D.length < 72057594037927936 then
      if hs : -2147483648 ≤ m.s ∧ m.s ≤ 2147483647 then
        if hd : (m.cur.map (·.1)).getD 0 ≤ 4 then
          let t := formatValueC D (decide (m.u < 0)) (decide (m.u = 0)) m.s m.cur w.toNat! (Char.ofNat a.toNat!)
            (Char.ofNat fill.toNat!) hL hs hd
          let (n, hx) := utf8Hex t
          s!"{n} {hx}"
        else "outside the premises"
      else "outside the premises"
    else "outside the premises"
  | ["U", u, s, code] =>
    let m := monOf u s code
    match minorUnits m.u m.s m.digits with
    | some v => s!"{v}"
    | none => "throw domain_error"
  | ["A", u, s, code, rs] =>
    let m := monOf u s code
    let ratios := if rs.isEmpty then [] else (rs.splitOn ",").map ratioOf
    let n := ratios.length
    if n = 0 ∨ n > 1048576 then "throw invalid_argument"
    else if ratios.any (fun r => r.1 < 0) then "throw invalid_argument"
    else
      -- the ratios at one scale: a i / 10^S
      let S := ratios.foldl (fun acc r => max acc r.2) (ratios.head!.2)
      let as := ratios.map (fun r => (r.1 * 10 ^ (S - r.2).toNat).toNat)
      let A := as.sum
      if A = 0 then "throw invalid_argument"
      else match unitsOf m.u m.s m.digits with
        | none => "throw domain_error"
        | some total =>
          let M := total.natAbs
          let q := quotas M A as
          let r := rems M A as
          let order := (orderInit n).mergeSort (fun a b => decide (r.getD a 0 ≥ r.getD b 0))
          let parts := give q order (M - q.sum)
          String.join (parts.map (fun (p : Nat) =>
            showMon (if total < 0 then -(p : Int) else (p : Int)) m.digits m.code ++ ";"))
  | ["T", u, s, code, parts] =>
    let m := monOf u s code
    let n := parts.toNat!
    if n = 0 ∨ n > 1048576 then "throw invalid_argument"
    else match unitsOf m.u m.s m.digits with
      | none => "throw domain_error"
      | some total =>
        String.join ((splitParts total.natAbs n).map
          (fun (p : Nat) => showMon (if total < 0 then -(p : Int) else (p : Int)) m.digits m.code ++ ";"))
  | ["M", a, b] =>
    let x : M := ⟨if a = "-" then 0 else 1, curOf a⟩
    let y : M := ⟨if b = "-" then 0 else 2, curOf b⟩
    s!"{showPlus (plus x y)} {showPlus (minus x y)}"
  | _ => "unknown line"

/-- One line after another, at most `fuel` of them (no `partial`: proof_check's K13 refuses the word). -/
def loop (stdin stdout : IO.FS.Stream) : Nat → IO Unit
  | 0 => pure ()
  | fuel + 1 => do
    let line ← stdin.getLine
    if line.isEmpty then return
    let line : String := String.ofList (line.toList.filter (fun c => c != '\n' && c != '\r'))
    if !line.isEmpty then
      let f := line.splitOn "\t"
      stdout.putStrLn s!"{f.head!} {runLine f}"
    loop stdin stdout fuel

def main : IO Unit := do
  loop (← IO.getStdin) (← IO.getStdout) 1000000000
