// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The oracle of crypto::cshake128 and cshake256 (tests/crypto/sha3_derived.cpp):
// Go's crypto/sha3 (NewCSHAKE128, NewCSHAKE256). One case a line on the
// standard input, its answer a line on the standard output:
//
//	<128|256> <N hex or -> <S hex or -> <data hex or -> <length>
//	    prints the first length bytes of cSHAKE(data) under N and S, in hex
package main

import (
	"bufio"
	"crypto/sha3"
	"encoding/hex"
	"fmt"
	"os"
	"strconv"
	"strings"
)

func unhex(s string) []byte {
	if s == "-" {
		return nil
	}
	b, err := hex.DecodeString(s)
	if err != nil {
		panic(err)
	}
	return b
}

func main() {
	in := bufio.NewScanner(os.Stdin)
	in.Buffer(make([]byte, 1<<20), 1<<26)
	out := bufio.NewWriter(os.Stdout)
	defer out.Flush()
	for in.Scan() {
		f := strings.Fields(in.Text())
		if len(f) != 5 {
			continue
		}
		n, _ := strconv.Atoi(f[4])
		var x *sha3.SHAKE
		if f[0] == "128" {
			x = sha3.NewCSHAKE128(unhex(f[1]), unhex(f[2]))
		} else {
			x = sha3.NewCSHAKE256(unhex(f[1]), unhex(f[2]))
		}
		x.Write(unhex(f[3]))
		b := make([]byte, n)
		x.Read(b)
		fmt.Fprintln(out, hex.EncodeToString(b))
		out.Flush()
	}
}
