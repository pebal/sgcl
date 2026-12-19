// The application/x-www-form-urlencoded oracle of Go's standard library
// (net/url) for tests/net/query_oracle.cpp: run, never read. The forms of
// query.py beside it:
//
//	query_oracle parse FILE    each line the hex of a text; prints, a line each,
//	                           ParseQuery's pairs as "HEXNAME=HEXVALUE" joined by
//	                           "," ("-" for none), the names in sorted order and
//	                           each name's values in their order (url.Values is a
//	                           map), then " ERR" when ParseQuery reported an error
//	                           (the pairs it kept still printed)
//	query_oracle encode FILE   each line pairs as parse prints them ("-" none);
//	                           prints, a line each, the hex of Values.Encode's text
//	                           (its names sorted), the bytes as they are
package main

import (
	"bufio"
	"encoding/hex"
	"fmt"
	"net/url"
	"os"
	"sort"
	"strings"
)

func pairs(line string) [][2]string {
	line = strings.TrimSpace(line)
	if line == "-" || line == "" {
		return nil
	}
	var out [][2]string
	for _, p := range strings.Split(line, ",") {
		kv := strings.SplitN(p, "=", 2)
		k, _ := hex.DecodeString(kv[0])
		v, _ := hex.DecodeString(kv[1])
		out = append(out, [2]string{string(k), string(v)})
	}
	return out
}

func main() {
	mode, path := os.Args[1], os.Args[2]
	f, err := os.Open(path)
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	defer f.Close()
	s := bufio.NewScanner(f)
	s.Buffer(make([]byte, 1<<20), 1<<24)
	w := bufio.NewWriter(os.Stdout)
	defer w.Flush()
	for s.Scan() {
		line := s.Text()
		if mode == "parse" {
			text, _ := hex.DecodeString(strings.TrimSpace(line))
			v, err := url.ParseQuery(string(text))
			names := make([]string, 0, len(v))
			for k := range v {
				names = append(names, k)
			}
			sort.Strings(names)
			var parts []string
			for _, k := range names {
				for _, x := range v[k] {
					parts = append(parts, hex.EncodeToString([]byte(k))+"="+hex.EncodeToString([]byte(x)))
				}
			}
			out := strings.Join(parts, ",")
			if out == "" {
				out = "-"
			}
			if err != nil {
				out += " ERR"
			}
			fmt.Fprintln(w, out)
		} else {
			v := url.Values{}
			for _, p := range pairs(line) {
				v.Add(p[0], p[1])
			}
			out := hex.EncodeToString([]byte(v.Encode()))
			if out == "" {
				out = "-"
			}
			fmt.Fprintln(w, out)
		}
	}
}
