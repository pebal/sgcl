// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The oracle of the multi byte encodings of txt (DESIGN 538, [25]):
// golang.org/x/text/encoding, an implementation of the WHATWG Encoding
// Standard from other hands, asked what the tables of sgcl/txt/encodings/
// answer, and written out as tests/txt/encoding_cjk_tests.h:
//
//   - every two byte sequence of each encoding (three for EUC-JP's JIS X
//     0212), decoded on its own: the text, or "none" where Go finds no
//     character; an FNV-1a hash a lead byte;
//   - every code point to U+2FFFF encoded on its own: the bytes, or none;
//     a hash a block of 4096;
//   - the texts of x/text's own test data (Rashomon in Japanese, the Sunzi
//     in Chinese, Unsu Joh-eun Nal in Korean, Candide), in UTF-8 in the
//     header, with the hash and the size of what Go makes of them.
//
// Go and the Encoding Standard differ in some cells, by rules the standard
// states. Those cells are found here by the rules themselves, from the
// standard's index files (the second argument, .ucd/whatwg/), never from
// the library's answers, and written as ranges with the rule's letter; the
// hashes leave them out, so that every other cell of every row and block is
// compared with Go:
//   U  the standard decodes the cell to a Private Use code point (Shift_JIS
//      pointers 8836..10715, the user-defined rows of index gb18030), or
//      writes one by those rows of the index; Go writes U+FFFD, or the four
//      byte ranges
//   G  GB18030-2022: the cells of the 18 rows of the gb18030 encoder's own
//      table (10.2.2 step 5) and A8 BC, and the code points they decode to
//      and are written from; Go's index is older
//   J  EUC-JP: a code point of index jis0212 alone, which only the decoder
//      reads (the standard: "It is only used by the EUC-JP decoder")
//   H  Big5: a code point whose every pointer is below (0xA1 - 0x81) × 157,
//      which index Big5 pointer excludes
//   P  a code point with more than one pointer, where the standard's index
//      pointer (first, Shift_JIS without 8272..8835, Big5's last of six) is
//      its choice and Go's may be another
//   S  U+0080 in Shift_JIS, U+00A5, U+203E and U+2212 in Shift_JIS and EUC-JP,
//      which the standard's encoders write as 0x80, 0x5C, 0x7E and U+FF0D
//   X  U+E5E5, which the gb18030 encoder refuses (10.2.2 step 3)
//
// Not in the Go standard library: run in a module of its own from the
// module cache, offline:
//
//	mkdir /tmp/cjk && cp tools/encoding_cjk_oracle.go /tmp/cjk/main.go && cd /tmp/cjk
//	printf 'module cjk\n\ngo 1.27.1\n\nrequire golang.org/x/text v0.42.0\n' > go.mod
//	GOFLAGS=-mod=mod GOPROXY=off go run . $HOME/go/pkg/mod/golang.org/x/text@v0.42.0/encoding/testdata \
//	    <tree>/.ucd/whatwg > <tree>/tests/txt/encoding_cjk_tests.h
package main

import (
	"bufio"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"unicode/utf8"

	"golang.org/x/text/encoding"
	"golang.org/x/text/encoding/japanese"
	"golang.org/x/text/encoding/korean"
	"golang.org/x/text/encoding/simplifiedchinese"
	"golang.org/x/text/encoding/traditionalchinese"
)

type named struct {
	name string
	enc  encoding.Encoding
}

var encodings = []named{
	{"shift_jis", japanese.ShiftJIS},
	{"euc_jp", japanese.EUCJP},
	{"gbk", simplifiedchinese.GBK},
	{"gb18030", simplifiedchinese.GB18030},
	{"big5", traditionalchinese.Big5},
	{"euc_kr", korean.EUCKR},
}


// index-<name>.txt of the standard: pointer -> code point
func readIndex(dir, name string) map[int]rune {
	f, err := os.Open(filepath.Join(dir, "index-"+name+".txt"))
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	defer f.Close()
	out := map[int]rune{}
	sc := bufio.NewScanner(f)
	for sc.Scan() {
		line := strings.TrimSpace(strings.SplitN(sc.Text(), "#", 2)[0])
		if line == "" {
			continue
		}
		fields := strings.Fields(line)
		p, _ := strconv.Atoi(fields[0])
		c, _ := strconv.ParseInt(strings.TrimPrefix(fields[1], "0x"), 16, 32)
		out[p] = rune(c)
	}
	return out
}

// code point -> its pointers, ascending
func pointersOf(index map[int]rune) map[rune][]int {
	out := map[rune][]int{}
	for p, c := range index {
		out[c] = append(out[c], p)
	}
	for _, ps := range out {
		sort.Ints(ps)
	}
	return out
}

type exempt struct {
	encoding string
	kind     byte // 'd' a decoded cell (lead << 8 | trail), 'e' an encoded code point
	first    uint32
	last     uint32
	reason   byte
}

var exempts []exempt

func addExempt(enc string, kind byte, cell uint32, reason byte) {
	n := len(exempts)
	if n > 0 {
		x := &exempts[n-1]
		if x.encoding == enc && x.kind == kind && x.reason == reason && x.last+1 == cell {
			x.last = cell
			return
		}
	}
	exempts = append(exempts, exempt{enc, kind, cell, cell, reason})
}

// the 18 rows of the gb18030 encoder's own table (10.2.2 step 5)
var gbCompat = [][3]int{
	{0xE78D, 0xA6, 0xD9}, {0xE78E, 0xA6, 0xDA}, {0xE78F, 0xA6, 0xDB}, {0xE790, 0xA6, 0xDC},
	{0xE791, 0xA6, 0xDD}, {0xE792, 0xA6, 0xDE}, {0xE793, 0xA6, 0xDF}, {0xE794, 0xA6, 0xEC},
	{0xE795, 0xA6, 0xED}, {0xE796, 0xA6, 0xF3}, {0xE81E, 0xFE, 0x59}, {0xE826, 0xFE, 0x61},
	{0xE82B, 0xFE, 0x66}, {0xE82C, 0xFE, 0x67}, {0xE832, 0xFE, 0x6D}, {0xE843, 0xFE, 0x7E},
	{0xE854, 0xFE, 0x90}, {0xE864, 0xFE, 0xA0},
}

func gbPointer(lead, trail int) int {
	if trail < 0x7F {
		return (lead-0x81)*190 + trail - 0x40
	}
	return (lead-0x81)*190 + trail - 0x41
}

func isPrivateUse(c rune) bool {
	return c >= 0xE000 && c <= 0xF8FF
}

// Why the standard and Go may differ in a decoded cell, or 0
func decodeReason(name string, lead, trail int, ix map[string]map[int]rune, gbChanged map[int]bool) byte {
	switch name {
	case "shift_jis":
		if !((lead >= 0x81 && lead <= 0x9F) || (lead >= 0xE0 && lead <= 0xFC)) {
			return 0
		}
		if !((trail >= 0x40 && trail <= 0x7E) || (trail >= 0x80 && trail <= 0xFC)) {
			return 0
		}
		off, leadOff := 0x40, 0x81
		if trail >= 0x7F {
			off = 0x41
		}
		if lead >= 0xA0 {
			leadOff = 0xC1
		}
		p := (lead-leadOff)*188 + trail - off
		if p >= 8836 && p <= 10715 {
			return 'U'
		}
	case "gbk", "gb18030":
		if lead < 0x81 || lead > 0xFE || trail < 0x40 || trail == 0x7F || trail > 0xFE {
			return 0
		}
		p := gbPointer(lead, trail)
		if gbChanged[p] {
			return 'G'
		}
		if c, ok := ix["gb18030"][p]; ok && isPrivateUse(c) {
			return 'U'
		}
	}
	return 0
}

// Why the standard and Go may differ in an encoded code point, or 0
func encodeReason(name string, c rune, ptrs map[string]map[rune][]int, gbChanged map[rune]bool) byte {
	switch name {
	case "shift_jis", "euc_jp":
		if c == 0xA5 || c == 0x203E || c == 0x2212 || (c == 0x80 && name == "shift_jis") {
			return 'S'
		}
		if name == "euc_jp" && c >= 0x80 && len(ptrs["jis0212"][c]) > 0 && len(ptrs["jis0208"][c]) == 0 {
			return 'J'
		}
		if len(ptrs["jis0208"][c]) > 1 {
			return 'P'
		}
	case "gbk", "gb18030":
		if c == 0xE5E5 {
			return 'X'
		}
		if gbChanged[c] {
			return 'G'
		}
		if isPrivateUse(c) && len(ptrs["gb18030"][c]) > 0 {
			return 'U'                // the user-defined rows of the index, written as two bytes
		}
		if len(ptrs["gb18030"][c]) > 1 {
			return 'P'
		}
	case "big5":
		ps := ptrs["big5"][c]
		if len(ps) == 0 {
			return 0
		}
		above := 0
		for _, p := range ps {
			if p >= (0xA1-0x81)*157 {
				above++
			}
		}
		if above == 0 {
			return 'H'
		}
		if above > 1 {
			return 'P'
		}
	}
	return 0
}

func fnv(data []byte, h uint64) uint64 {
	for _, b := range data {
		h ^= uint64(b)
		h *= 1099511628211
	}
	return h
}

const fnvBasis = 14695981039346656037

func decodeOne(e encoding.Encoding, in []byte) ([]byte, bool) {
	out, err := e.NewDecoder().Bytes(in)
	if err != nil || strings.ContainsRune(string(out), utf8.RuneError) {
		return nil, false
	}
	return out, true
}

func encodeOne(e encoding.Encoding, r rune) ([]byte, bool) {
	out, err := e.NewEncoder().Bytes([]byte(string(r)))
	if err != nil {
		return nil, false
	}
	return out, true
}

func literal(s string) string {
	var b strings.Builder
	b.WriteString("\"")
	for _, r := range s {
		switch {
		case r == '"' || r == '\\':
			b.WriteString(`\` + string(r))
		case r == '\n':
			b.WriteString(`\n"` + "\n        \"")
		case r < 0x20 || r == 0x7F:
			fmt.Fprintf(&b, `\x%02X""`, r)
		default:
			b.WriteRune(r)
		}
	}
	b.WriteString("\"")
	return b.String()
}

func main() {
	if len(os.Args) != 3 {
		fmt.Fprintln(os.Stderr, "usage: encoding_cjk_oracle <x/text/encoding/testdata> <.ucd/whatwg>")
		os.Exit(2)
	}
	ix := map[string]map[int]rune{}
	ptrs := map[string]map[rune][]int{}
	for _, name := range []string{"jis0208", "jis0212", "gb18030", "big5"} {
		ix[name] = readIndex(os.Args[2], name)
		ptrs[name] = pointersOf(ix[name])
	}
	// GB18030-2022: the pointers of the 18 rows and of A8 BC (U+1E3F now,
	// U+E7C7 before: index gb18030 ranges code point's pointer 7457), the
	// code points those pointers decode to, the 18 and U+E7C7
	gbChangedPointers := map[int]bool{gbPointer(0xA8, 0xBC): true}
	gbChangedPoints := map[rune]bool{0xE7C7: true}
	for _, row := range gbCompat {
		gbChangedPointers[gbPointer(row[1], row[2])] = true
		gbChangedPoints[rune(row[0])] = true
	}
	for p := range gbChangedPointers {
		if c, ok := ix["gb18030"][p]; ok {
			gbChangedPoints[c] = true
		}
	}
	fmt.Print(`//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// Generated by tools/encoding_cjk_oracle.go from golang.org/x/text v0.42.0
// and the index files of the WHATWG Encoding Standard: do not edit. What
// Go's implementation of the standard makes of every two byte sequence and
// every code point of the multi byte encodings, as FNV-1a hashes that leave
// out the cells where the standard and Go differ by a rule of the standard
// (CjkExempts: the rules are in the tool's comment), and of the texts of
// its test data.

namespace ucd {
    struct CjkRow {
        const char* encoding;
        uint32_t lead;        // a lead byte, or 0x8F00 | lead for EUC-JP's three bytes
        uint64_t hash;        // of every trail 0x40..0xFE not exempt: the text, or 0xFF where Go finds none
    };

    struct CjkBlock {
        const char* encoding;
        uint32_t first;       // code points first..first + 4095
        uint64_t hash;        // of every code point not exempt: its bytes, or 0x00 0xFF where Go writes none
    };

    struct CjkExempt {
        const char* encoding;
        char kind;            // 'd': decoded cells, lead << 8 | trail; 'e': encoded code points
        uint32_t first;
        uint32_t last;
        char reason;          // U, G, J, H, P, S or X (tools/encoding_cjk_oracle.go)
    };

    struct CjkText {
        const char* encoding;
        const char* text;     // UTF-8
        size_t encoded_size;
        uint64_t encoded_hash;
    };

`)
	gbChangedSet := map[int]bool{}
	for p := range gbChangedPointers {
		gbChangedSet[p] = true
	}
	fmt.Println("    inline constexpr CjkRow CjkRows[] = {")
	for _, n := range encodings {
		leads := []uint32{}
		for l := uint32(0x81); l <= 0xFE; l++ {
			leads = append(leads, l)
		}
		if n.name == "euc_jp" {
			for l := uint32(0xA1); l <= 0xFE; l++ {
				leads = append(leads, 0x8F00|l)
			}
		}
		for _, l := range leads {
			h := uint64(fnvBasis)
			for t := 0x40; t <= 0xFE; t++ {
				if l <= 0xFF {
					if r := decodeReason(n.name, int(l), t, ix, gbChangedSet); r != 0 {
						addExempt(n.name, 'd', l<<8|uint32(t), r)
						continue
					}
				}
				in := []byte{byte(l), byte(t)}
				if l > 0xFF {
					in = []byte{0x8F, byte(l), byte(t)}
				}
				if out, ok := decodeOne(n.enc, in); ok {
					h = fnv(out, h)
				} else {
					h = fnv([]byte{0xFF}, h)
				}
			}
			fmt.Printf("        {\"%s\", 0x%X, 0x%016Xull},\n", n.name, l, h)
		}
	}
	fmt.Print("    };\n\n")
	fmt.Println("    inline constexpr CjkBlock CjkBlocks[] = {")
	for _, n := range encodings {
		for first := rune(0); first < 0x30000; first += 4096 {
			h := uint64(fnvBasis)
			for r := first; r < first+4096; r++ {
				if r >= 0xD800 && r < 0xE000 {
					continue
				}
				if reason := encodeReason(n.name, r, ptrs, gbChangedPoints); reason != 0 {
					addExempt(n.name, 'e', uint32(r), reason)
					continue
				}
				if out, ok := encodeOne(n.enc, r); ok {
					h = fnv(out, h)
				} else {
					h = fnv([]byte{0x00, 0xFF}, h)
				}
			}
			fmt.Printf("        {\"%s\", 0x%X, 0x%016Xull},\n", n.name, first, h)
		}
	}
	fmt.Print("    };\n\n")
	fmt.Println("    inline constexpr CjkExempt CjkExempts[] = {")
	for _, x := range exempts {
		fmt.Printf("        {\"%s\", '%c', 0x%X, 0x%X, '%c'},\n", x.encoding, x.kind, x.first, x.last, x.reason)
	}
	fmt.Print("    };\n\n")
	texts := []struct{ name, file string }{
		{"shift_jis", "rashomon-utf-8.txt"},
		{"euc_jp", "rashomon-utf-8.txt"},
		{"iso_2022_jp", "rashomon-utf-8.txt"},
		{"gbk", "sunzi-bingfa-simplified-utf-8.txt"},
		{"gb18030", "candide-utf-8.txt"},
		{"big5", "sunzi-bingfa-traditional-utf-8.txt"},
		{"euc_kr", "unsu-joh-eun-nal-utf-8.txt"},
	}
	byName := map[string]encoding.Encoding{"iso_2022_jp": japanese.ISO2022JP}
	for _, n := range encodings {
		byName[n.name] = n.enc
	}
	fmt.Println("    inline constexpr CjkText CjkTexts[] = {")
	for _, t := range texts {
		data, err := os.ReadFile(filepath.Join(os.Args[1], t.file))
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		out, err := byName[t.name].NewEncoder().Bytes(data)
		if err != nil {
			fmt.Fprintln(os.Stderr, t.name, err)
			os.Exit(1)
		}
		fmt.Printf("        {\"%s\",\n        %s,\n        %d, 0x%016Xull},\n", t.name, literal(string(data)),
			len(out), fnv(out, fnvBasis))
	}
	fmt.Println("    };\n}")
}
