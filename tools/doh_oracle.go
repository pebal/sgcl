// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The Go side of the DNS over HTTPS test (tests/net/dns_server_encrypted.cpp):
// Go's net/http client (HTTP/2 over TLS, the roots of -ca) sends DNS
// messages to -url as RFC 8484 has them and prints what came back, one
// line per request:
//
//	<method> <status> <content-type> <cache-control> <rcode> <answers>
//
// The query of each argument "NAME TYPE" (TYPE a number) is written by hand
// (Go's DNS message code is internal to its standard library). The pair
// "-raw S", after "--" (the flags end there), sends S itself as the body
// with -method ("GET" puts it in ?dns=, base64url without padding), for the
// status codes of malformed requests. Built by the test with `go build`.
package main

import (
	"bytes"
	"crypto/tls"
	"crypto/x509"
	"encoding/base64"
	"encoding/binary"
	"flag"
	"fmt"
	"io"
	"net/http"
	"os"
	"strconv"
	"strings"
	"time"
)

func query(name string, qtype uint16) []byte {
	var b bytes.Buffer
	b.Write([]byte{0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0})
	for _, l := range strings.Split(strings.TrimSuffix(name, "."), ".") {
		b.WriteByte(byte(len(l)))
		b.WriteString(l)
	}
	b.WriteByte(0)
	binary.Write(&b, binary.BigEndian, qtype)
	binary.Write(&b, binary.BigEndian, uint16(1))
	return b.Bytes()
}

func main() {
	url := flag.String("url", "", "the DoH server's URL")
	ca := flag.String("ca", "", "the roots, PEM")
	method := flag.String("method", "POST", "POST or GET")
	ctype := flag.String("type", "application/dns-message", "the POST's Content-Type")
	flag.Parse()
	pool := x509.NewCertPool()
	pem, err := os.ReadFile(*ca)
	if err != nil || !pool.AppendCertsFromPEM(pem) {
		fmt.Fprintln(os.Stderr, "bad -ca")
		os.Exit(2)
	}
	tr := &http.Transport{TLSClientConfig: &tls.Config{RootCAs: pool}, ForceAttemptHTTP2: true}
	client := &http.Client{Transport: tr, Timeout: 10 * time.Second}
	for i := 0; i < flag.NArg(); i += 2 {
		var body []byte
		if flag.Arg(i) == "-raw" {
			body = []byte(flag.Arg(i + 1))
		} else {
			t, _ := strconv.Atoi(flag.Arg(i + 1))
			body = query(flag.Arg(i), uint16(t))
		}
		var req *http.Request
		if *method == "GET" {
			req, _ = http.NewRequest("GET", *url+"?dns="+base64.RawURLEncoding.EncodeToString(body), nil)
		} else {
			req, _ = http.NewRequest(*method, *url, bytes.NewReader(body))
			req.Header.Set("Content-Type", *ctype)
		}
		req.Header.Set("Accept", "application/dns-message")
		res, err := client.Do(req)
		if err != nil {
			fmt.Println("ERR", err)
			continue
		}
		data, _ := io.ReadAll(res.Body)
		res.Body.Close()
		rcode, answers := -1, -1
		if len(data) >= 12 && res.StatusCode == 200 {
			rcode = int(data[3] & 15)
			answers = int(binary.BigEndian.Uint16(data[6:8]))
		}
		cc := res.Header.Get("Cache-Control")
		if cc == "" {
			cc = "-"
		}
		ct := res.Header.Get("Content-Type")
		if ct == "" {
			ct = "-"
		}
		fmt.Printf("%s %d %s %s %d %d %s\n", req.Method, res.StatusCode, ct, cc, rcode, answers, res.Proto)
	}
}
