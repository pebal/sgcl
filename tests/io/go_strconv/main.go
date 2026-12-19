// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0

// The oracle of IoFlags_Tests.GoStrconvAgreesOnMadeTexts (tests/io/flags.cpp):
// a text a line on standard input; for each, one line of three answers,
// strconv.ParseFloat(s, 64), ParseInt(s, 0, 64) and ParseUint(s, 0, 64),
// each "s" (ErrSyntax), "o <bits>" (no error) or "r <bits>" (ErrRange),
// the bits in hexadecimal (a float's math.Float64bits, "nan" for a NaN),
// "e" for any other error.
package main

import (
	"bufio"
	"errors"
	"fmt"
	"math"
	"os"
	"strconv"
)

func answer(bits uint64, nan bool, err error) string {
	value := fmt.Sprintf("%016x", bits)
	if nan {
		value = "nan"
	}
	switch {
	case err == nil:
		return "o " + value
	case errors.Is(err, strconv.ErrSyntax):
		return "s"
	case errors.Is(err, strconv.ErrRange):
		return "r " + value
	}
	return "e"
}

func main() {
	in := bufio.NewScanner(os.Stdin)
	in.Buffer(make([]byte, 1<<20), 1<<20)
	out := bufio.NewWriter(os.Stdout)
	defer out.Flush()
	for in.Scan() {
		s := in.Text()
		f, ferr := strconv.ParseFloat(s, 64)
		i, ierr := strconv.ParseInt(s, 0, 64)
		u, uerr := strconv.ParseUint(s, 0, 64)
		fmt.Fprintf(out, "%s|%s|%s\n", answer(math.Float64bits(f), math.IsNaN(f), ferr), answer(uint64(i), false, ierr), answer(u, false, uerr))
	}
}
