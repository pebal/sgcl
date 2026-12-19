// Same shape as benchmarks/string.cpp: the cost of a string kept in
// objects (Go's string: a pointer and a length, the bytes immutable).
//   string [op=make|copy|hash1|hashn|substr|trim] [len=10]
//   make: 2 M strings made from tokens of a byte buffer, each stored in a node
//   copy: 2 M strings copied from one node to another, in order
//   hash1: 2 M strings each hashed once (hash/maphash, what a map does)
//   hashn: 2 M strings each hashed eight times in a row
//   substr: 2 M pieces [1, len - 1) of the strings, each kept in a node
//   trim: 2 M strings with a space at both ends trimmed, each kept in a node
//   whole: 2 M strings made of the whole of a string (s[:]: the same bytes),
//     each kept in a node
//   build_char, build_piece: strings of len bytes built by a strings.Builder
//     one byte at a time (WriteByte) or in pieces of 16 (WriteString), as
//     many as 32 MiB of text per pass, each String() kept in one of 1024
//     nodes in turn; ns/op is per string, the mean of the last three of
//     four passes (benchmarks/core/string.cpp's build ops)
//   plus_slice_lit, plus_str_slice: 2 M strings of a piece of len bytes
//     (the bytes [1, len + 1) of a string of len + 2, a substring sharing
//     its bytes) with ".jpg" after it, or after a kept "prefix:", each new
//     string kept in a node; 2 M, fewer where 256 MB of text holds fewer;
//     ns/op the mean of the last three of four passes (benchmarks/core/
//     string.cpp's plus ops)
// Past 1000 characters the count is what 256 MB of text holds (at least 16).
// Prints nanoseconds per operation.
package main

import (
	"fmt"
	"hash/maphash"
	"math/rand"
	"os"
	"runtime"
	"strconv"
	"strings"
	"time"
	"unsafe"
)

var count = 2000000

type node struct {
	s string
}

var sink uint64

func main() {
	op := "make"
	if len(os.Args) > 1 {
		op = os.Args[1]
	}
	length := 10
	if len(os.Args) > 2 {
		length, _ = strconv.Atoi(os.Args[2])
	}
	if op == "build_char" || op == "build_piece" {
		build(op == "build_char", length)
		return
	}
	if op == "plus_slice_lit" || op == "plus_str_slice" {
		plus(op, length)
		return
	}
	if length > 1000 {
		count = (256 << 20) / length
		if count < 16 {
			count = 16
		}
	}
	rng := rand.New(rand.NewSource(1))
	buffer := make([]byte, count*length)
	for i := range buffer {
		buffer[i] = byte('a' + rng.Intn(26))
	}
	nodes := make([]*node, count)
	for i := range nodes {
		nodes[i] = &node{}
	}
	var ns float64
	switch op {
	case "make":
		runtime.GC()
		t0 := time.Now()
		for i := 0; i < count; i++ {
			nodes[i].s = string(buffer[i*length : (i+1)*length])
		}
		ns = float64(time.Since(t0).Nanoseconds()) / float64(count)
	default:
		for i := 0; i < count; i++ {
			nodes[i].s = string(buffer[i*length : (i+1)*length])
		}
		switch op {
		case "substr", "trim":
			if op == "trim" {
				padded := make([]byte, length+2)
				padded[0], padded[length+1] = ' ', ' '
				for i := 0; i < count; i++ {
					copy(padded[1:], buffer[i*length:(i+1)*length])
					nodes[i].s = string(padded)
				}
			}
			pieces := make([]*node, count)
			for i := range pieces {
				pieces[i] = &node{}
			}
			runtime.GC()
			t0 := time.Now()
			if op == "trim" {
				for i := 0; i < count; i++ {
					pieces[i].s = strings.TrimSpace(nodes[i].s)
				}
			} else {
				for i := 0; i < count; i++ {
					pieces[i].s = nodes[i].s[1 : length-1]
				}
			}
			ns = float64(time.Since(t0).Nanoseconds()) / float64(count)
			sink += uint64(len(pieces[7].s))
		case "copy", "whole":
			targets := make([]*node, count)
			for i := range targets {
				targets[i] = &node{}
			}
			runtime.GC()
			t0 := time.Now()
			if op == "whole" {
				for i := 0; i < count; i++ {
					targets[i].s = nodes[i].s[:]
				}
			} else {
				for i := 0; i < count; i++ {
					targets[i].s = nodes[i].s
				}
			}
			ns = float64(time.Since(t0).Nanoseconds()) / float64(count)
			sink += uint64(len(targets[7].s))
		case "hash1", "hashn":
			times := 1
			if op == "hashn" {
				times = 8
			}
			seed := maphash.MakeSeed()
			var sum uint64
			t0 := time.Now()
			for i := 0; i < count; i++ {
				for k := 0; k < times; k++ {
					sum += maphash.String(seed, nodes[i].s)
				}
			}
			ns = float64(time.Since(t0).Nanoseconds()) / float64(count) / float64(times)
			sink += sum
		default:
			fmt.Fprintf(os.Stderr, "string: unknown op %s\n", op)
			os.Exit(2)
		}
	}
	fmt.Printf("go op=%s len=%d ns/op=%.2f\n", op, length, ns)
}

const buildPiece = 16

//go:noinline
func built(src []byte, length int, byChar bool) string {
	var b strings.Builder
	if byChar {
		for i := 0; i < length; i++ {
			b.WriteByte(src[i])
		}
	} else {
		for i := 0; i < length; i += buildPiece {
			end := i + buildPiece
			if end > length {
				end = length
			}
			b.Write(src[i:end])
		}
	}
	return b.String()
}

func build(byChar bool, length int) {
	if length <= 0 {
		fmt.Fprintf(os.Stderr, "string: a build of no characters\n")
		os.Exit(2)
	}
	strings_ := (32 << 20) / length
	rng := rand.New(rand.NewSource(1))
	source := make([]byte, length+buildPiece+4096)
	for i := range source {
		source[i] = byte('a' + rng.Intn(26))
	}
	nodes := make([]*node, 1024)
	for i := range nodes {
		nodes[i] = &node{}
	}
	const passes = 4
	sum, total := 0.0, 0
	for p := 0; p < passes; p++ {
		t0 := time.Now()
		for i := 0; i < strings_; i++ {
			n := nodes[i&1023]
			n.s = built(source[(i*61)%4096:], length, byChar)
			total += len(n.s)
		}
		ns := float64(time.Since(t0).Nanoseconds()) / float64(strings_)
		if p > 0 {
			sum += ns
		}
	}
	if total != strings_*length*passes {
		fmt.Fprintf(os.Stderr, "string: a built string of the wrong size\n")
		os.Exit(1)
	}
	op := "build_piece"
	if byChar {
		op = "build_char"
	}
	v := sum / (passes - 1)
	fmt.Printf("go op=%s len=%d strings=%d ns/op=%.2f ns/char=%.3f\n", op, length, strings_, v, v/float64(length))
}

func plus(op string, length int) {
	if length <= 0 {
		fmt.Fprintf(os.Stderr, "string: a piece of no characters\n")
		os.Exit(2)
	}
	whole := length + 2
	if c := (256 << 20) / whole; c < count {
		count = c
	}
	rng := rand.New(rand.NewSource(1))
	buffer := make([]byte, count*whole)
	for i := range buffer {
		buffer[i] = byte('a' + rng.Intn(26))
	}
	pieces := make([]string, count)
	for i := 0; i < count; i++ {
		owner := string(buffer[i*whole : (i+1)*whole])
		pieces[i] = owner[1 : 1+length]
		if len(pieces[i]) != length || unsafe.Pointer(unsafe.StringData(pieces[i])) != unsafe.Add(unsafe.Pointer(unsafe.StringData(owner)), 1) {
			fmt.Fprintf(os.Stderr, "string: %s: a piece that is not %d bytes of its string\n", op, length)
			os.Exit(1)
		}
	}
	prefix := string([]byte("prefix:"))
	targets := make([]*node, count)
	for i := range targets {
		targets[i] = &node{}
	}
	lit := op == "plus_slice_lit"
	runtime.GC()
	const passes = 4
	sum, total := 0.0, 0
	for p := 0; p < passes; p++ {
		if p > 0 {
			for i := 0; i < count; i++ {
				targets[i].s = ""
			}
		}
		t0 := time.Now()
		if lit {
			for i := 0; i < count; i++ {
				targets[i].s = pieces[i] + ".jpg"
			}
		} else {
			for i := 0; i < count; i++ {
				targets[i].s = prefix + pieces[i]
			}
		}
		ns := float64(time.Since(t0).Nanoseconds()) / float64(count)
		if p > 0 {
			sum += ns
		}
		total += len(targets[count-1].s)
	}
	want := length + 7
	if lit {
		want = length + 4
	}
	if total != want*passes {
		fmt.Fprintf(os.Stderr, "string: %s: a result of the wrong size\n", op)
		os.Exit(1)
	}
	fmt.Printf("go op=%s len=%d ns/op=%.2f\n", op, length, sum/(passes-1))
}
