// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The Go side of benchmarks/txt/multi_search.cpp: the same texts, the same
// cases (strings.NewReplacer; the 32 words counted by a regexp of their
// alternation, the standard library having no Aho–Corasick).
//
//	multi_search <replace_html|replace_vars|count_words>
package main

import (
	"fmt"
	"os"
	"regexp"
	"strings"
	"time"
)

var sink int

func splitmix(s *uint64) uint64 {
	*s += 0x9e3779b97f4a7c15
	z := *s
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9
	z = (z ^ (z >> 27)) * 0x94d049bb133111eb
	return z ^ (z >> 31)
}

var words = []string{
	"ala", "ma", "kota", "a", "kot", "ma", "ale", "dom", "przy", "drodze", "<b>", "&amp;", "\"cytat\"", "{name}",
	"{city}", "{date}", "zielony", "las", "rzeka", "most", "miasto", "wieś", "pole", "droga", "słońce",
	"deszcz", "wiatr", "{id}", "{total}", "x<y", "a&b", "'tak'",
}

func texts() []string {
	seed := uint64(5)
	var out []string
	for k := 0; k < 64; k++ {
		var b strings.Builder
		for b.Len() < 4000 {
			b.WriteString(words[splitmix(&seed)%32])
			b.WriteByte(' ')
		}
		out = append(out, b.String())
	}
	return out
}

func runFor(f func(i int) int, seconds float64) float64 {
	calls := 0
	acc := 0
	t0 := time.Now()
	i := 0
	var wall float64
	for {
		for k := 0; k < 64; k++ {
			acc += f(i & 63)
			i++
		}
		calls += 64
		wall = time.Since(t0).Seconds()
		if wall >= seconds {
			break
		}
	}
	sink = acc
	return wall * 1e9 / float64(calls)
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: multi_search <replace_html|replace_vars|count_words>")
		os.Exit(2)
	}
	what := os.Args[1]
	ts := texts()
	var f func(i int) int
	switch what {
	case "replace_html":
		r := strings.NewReplacer("&", "&amp;", "<", "&lt;", ">", "&gt;", "\"", "&quot;", "'", "&#39;")
		f = func(i int) int { return len(r.Replace(ts[i])) }
	case "replace_vars":
		r := strings.NewReplacer("{name}", "Ola", "{city}", "Kraków", "{date}", "2026-10-06", "{id}", "42",
			"{total}", "12,50 zł", "{user}", "ola", "{mail}", "ola@example.com", "{x}", "y")
		f = func(i int) int { return len(r.Replace(ts[i])) }
	case "count_words":
		var quoted []string
		for _, w := range words {
			quoted = append(quoted, regexp.QuoteMeta(w))
		}
		re := regexp.MustCompile(strings.Join(quoted, "|"))
		f = func(i int) int { return len(re.FindAllStringIndex(ts[i], -1)) }
	default:
		fmt.Fprintln(os.Stderr, "unknown case", what)
		os.Exit(2)
	}
	runFor(f, 0.25)
	ns := runFor(f, 2.0)
	fmt.Printf("multi_search %s variant=go ns/op=%.2f\n", what, ns)
}
