// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0

// A reference of xml's writers in tests/encoding/xml_references.cpp: Go's
// encoding/xml Decoder (Strict, the default) reads each document given and
// prints its tokens in the form of xml_tree.py beside it:
//
//	go_tree <file>...
//
// For each file its events, a line each, then "%%end": "D <version>
// <encoding>" for the XML declaration, "S {uri}local" and its attributes
// "A {uri}local <hex>" sorted (the namespace declarations left out), "T
// <hex>" text (adjacent pieces joined), "C <hex>" a comment, "P <target>
// <hex>" an instruction, "E" an end tag; or "error <why>". Text outside the
// root element is left out, as sax leaves it out.
package main

import (
	"bufio"
	"bytes"
	"encoding/hex"
	"encoding/xml"
	"fmt"
	"io"
	"os"
	"regexp"
	"sort"
	"strings"
)

var pseudo = regexp.MustCompile(`(version|encoding)\s*=\s*["']([^"']*)["']`)

func name(n xml.Name) string {
	return "{" + n.Space + "}" + n.Local
}

func events(data []byte) ([]string, error) {
	d := xml.NewDecoder(bytes.NewReader(data))
	var out []string
	var text strings.Builder
	pending := false
	depth := 0
	flush := func() {
		if pending {
			if depth > 0 {
				out = append(out, "T "+hex.EncodeToString([]byte(text.String())))
			}
			text.Reset()
			pending = false
		}
	}
	for {
		t, err := d.Token()
		if err == io.EOF {
			break
		}
		if err != nil {
			return nil, err
		}
		switch v := t.(type) {
		case xml.StartElement:
			flush()
			depth++
			out = append(out, "S "+name(v.Name))
			var attrs []string
			for _, a := range v.Attr {
				if a.Name.Space == "xmlns" || (a.Name.Space == "" && a.Name.Local == "xmlns") {
					continue
				}
				attrs = append(attrs, "A "+name(a.Name)+" "+hex.EncodeToString([]byte(a.Value)))
			}
			sort.Strings(attrs)
			out = append(out, attrs...)
		case xml.EndElement:
			flush()
			depth--
			out = append(out, "E")
		case xml.CharData:
			text.Write(v)
			pending = true
		case xml.Comment:
			flush()
			out = append(out, "C "+hex.EncodeToString(v))
		case xml.ProcInst:
			flush()
			if v.Target == "xml" {
				version, encoding := "-", "-"
				for _, m := range pseudo.FindAllStringSubmatch(string(v.Inst), -1) {
					if m[1] == "version" {
						version = m[2]
					} else {
						encoding = m[2]
					}
				}
				out = append(out, "D "+version+" "+encoding)
			} else {
				out = append(out, "P "+v.Target+" "+hex.EncodeToString(v.Inst))
			}
		case xml.Directive:
			flush()
			out = append(out, "X "+hex.EncodeToString(v))
		}
	}
	flush()
	return out, nil
}

func main() {
	w := bufio.NewWriter(os.Stdout)
	defer w.Flush()
	for _, path := range os.Args[1:] {
		data, err := os.ReadFile(path)
		if err != nil {
			fmt.Fprintf(w, "error %v\n%%%%end\n", err)
			continue
		}
		lines, err := events(data)
		if err != nil {
			fmt.Fprintf(w, "error %s\n", strings.ReplaceAll(err.Error(), "\n", " "))
		} else {
			for _, l := range lines {
				fmt.Fprintln(w, l)
			}
		}
		fmt.Fprintln(w, "%%end")
	}
}
