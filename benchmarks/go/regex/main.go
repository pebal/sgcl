// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The Go side of benchmarks/txt/regex.cpp's three ops beside Go, the same
// bytes drawn by splitmix64 from the same words:
//
//	regex <op> [count]
//	replace_func  every [a-z]+ of 4000 bytes wrapped in <> by ReplaceAllStringFunc
//	set           sixteen patterns asked of a log line by MatchString each,
//	              the indices of those that match (Go has no set of patterns)
//	build         (\d{4})-(\d{2})-(\d{2}) compiled by regexp.Compile, the
//	              pattern of the C++ build op
//	build_large   a{1000} nineteen times compiled, the C++ build_large op
//	letgo         the same, a thousand times, each let go of: the C++ letgo
//	              op's loop (its nested pattern Go refuses), peak RSS the figure
//
// Prints "go op=<op> count=<n> ns/op=<ns>".
package main

import (
	"fmt"
	"os"
	"regexp"
	"strconv"
	"strings"
	"time"
)

const texts = 64
const bytes = 4000

var sink int

func splitmix(s *uint64) uint64 {
	*s += 0x9e3779b97f4a7c15
	z := *s
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9
	z = (z ^ (z >> 27)) * 0x94d049bb133111eb
	return z ^ (z >> 31)
}

func corpus() []string {
	words := []string{"ala", "ma", "trawa", "a", "dom", "przy", "ale", "zielona", "rosnie", "tam",
		"obok", "domu", "numer", "email", "biuro", "firma", "pl", "com", "org", "sam"}
	seed := uint64(7)
	var out []string
	for k := 0; k < texts; k++ {
		t := ""
		for len(t) < bytes {
			t += words[splitmix(&seed)%20]
			if splitmix(&seed)%8 != 0 {
				t += " "
			} else {
				t += "\n"
			}
		}
		out = append(out, t)
	}
	return out
}

var setPatterns = []string{
	"^GET ", "^POST ", "error", "(?i)timeout", `\d{3} \d+$`, "(?i)warn", `user=\w+`, `/api/v\d+/`,
	`\b5\d\d\b`, "ms$", "panic:", "retry", "Mozilla", `\.png `, "x-request-id", "(?i)denied",
}

func lines() []string {
	methods := []string{"GET", "POST", "PUT", "DELETE"}
	paths := []string{"/api/v1/users", "/static/logo.png", "/api/v2/orders", "/health", "/login"}
	tails := []string{"ok", "error: database timeout", "warn slow", "user=jan retry", "denied", "panic: nil"}
	seed := uint64(11)
	var out []string
	for k := 0; k < texts; k++ {
		line := methods[splitmix(&seed)%4] + " " + paths[splitmix(&seed)%5] + " HTTP/1.1 " + tails[splitmix(&seed)%6]
		line += " agent=Mozilla/5.0 x-request-id=" + strconv.FormatUint(splitmix(&seed)%1000000, 10)
		line += " " + strconv.FormatUint(200+splitmix(&seed)%400, 10)
		line += " " + strconv.FormatUint(splitmix(&seed)%5000, 10)
		out = append(out, line)
	}
	return out
}

func timed(count int, f func(i int)) float64 {
	warm := count / 10
	if warm > 2000 {
		warm = 2000
	}
	if warm < 1 {
		warm = 1
	}
	for i := 0; i < warm; i++ {
		f(i)
	}
	t0 := time.Now()
	for i := 0; i < count; i++ {
		f(i)
	}
	return float64(time.Since(t0).Nanoseconds()) / float64(count)
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: regex <replace_func|set|build|build_large|letgo> [count]")
		os.Exit(2)
	}
	op := os.Args[1]
	count := 0
	if len(os.Args) > 2 {
		count, _ = strconv.Atoi(os.Args[2])
	}
	var ns float64
	switch op {
	case "replace_func":
		if count == 0 {
			count = 20000
		}
		re := regexp.MustCompile("[a-z]+")
		ts := corpus()
		ns = timed(count, func(i int) {
			sink += len(re.ReplaceAllStringFunc(ts[i%texts], func(s string) string { return "<" + s + ">" }))
		})
	case "set":
		if count == 0 {
			count = 200000
		}
		var res []*regexp.Regexp
		for _, p := range setPatterns {
			res = append(res, regexp.MustCompile(p))
		}
		ls := lines()
		ns = timed(count, func(i int) {
			var found []int
			for k, re := range res {
				if re.MatchString(ls[i%texts]) {
					found = append(found, k)
				}
			}
			sink += len(found)
		})
	case "build":
		if count == 0 {
			count = 100000
		}
		ns = timed(count, func(i int) {
			re, err := regexp.Compile(`(\d{4})-(\d{2})-(\d{2})`)
			if err == nil {
				sink += re.NumSubexp()
			}
		})
	case "build_large", "letgo":
		if count == 0 {
			count = 2000
			if op == "letgo" {
				count = 1000
			}
		}
		pattern := strings.Repeat("a{1000}", 19)
		ns = timed(count, func(i int) {
			re, err := regexp.Compile(pattern)
			if err == nil {
				sink += re.NumSubexp() + 1
			}
		})
	default:
		fmt.Fprintln(os.Stderr, "regex: no op called", op)
		os.Exit(2)
	}
	fmt.Printf("go op=%s count=%d ns/op=%.2f\n", op, count, ns)
}
