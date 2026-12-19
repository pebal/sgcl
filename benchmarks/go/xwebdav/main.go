// A WebDAV server in Go for the webdav benchmark's server comparison
// (DESIGN 625: the module's server on io::fs against Go's): golang.org/x/net/webdav's
// Handler over webdav.Dir, its locks in memory (webdav.NewMemLS), under
// /dav on 127.0.0.1 — the same tree and the same clients as the module's
// server (benchmarks/net/webdav.cpp's sgcl client, benchmarks/go/webdav's Go
// client) — so that the two servers are what differs.
//
//	xwebdav serve DIR    prints "port N", serves until killed
//
// A module of its own (golang.org/x/net), built from the module cache without
// the network: GOFLAGS=-mod=mod GOPROXY=off GOSUMDB=off, its go.mod written
// when missing (go.mod and go.sum are not kept in the tree):
//
//	module xwebdavbench
//	go 1.26
//	require golang.org/x/net v0.61.0
package main

import (
	"fmt"
	"net"
	"net/http"
	"os"

	"golang.org/x/net/webdav"
)

func main() {
	if len(os.Args) < 3 || os.Args[1] != "serve" {
		fmt.Fprintln(os.Stderr, "usage: xwebdav serve DIR")
		os.Exit(2)
	}
	h := &webdav.Handler{Prefix: "/dav", FileSystem: webdav.Dir(os.Args[2]), LockSystem: webdav.NewMemLS()}
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	fmt.Printf("port %d\n", l.Addr().(*net.TCPAddr).Port)
	os.Stdout.Sync()
	http.Serve(l, h)
}
