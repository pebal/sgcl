// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The independent oracle of float16's text (sgcl/core/float16.h): Swift's
// Float16, whose description is the shortest decimal that reads back as
// the value, printed for every one of the 65536 bit patterns, one line
// each: the bits in hex and the description. tools/float16_oracle.py reads
// it, compares it with its own exact computation from the definition and
// writes tests/numeric/float16_vectors.h:
//
//     swiftc -O tools/float16_oracle.swift -o /tmp/f16 && /tmp/f16 > /tmp/f16.txt
//     python3 -I tools/float16_oracle.py /tmp/f16.txt > tests/numeric/float16_vectors.h
for bits in 0..<65536 {
    let h = Float16(bitPattern: UInt16(bits))
    print(String(bits, radix: 16), h.description)
}
