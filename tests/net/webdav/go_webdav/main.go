// A WebDAV server of golang.org/x/net/webdav (v0.61.0 of the Go module
// cache), the independent implementation tests/net/webdav/go_server.cpp
// runs the library's client against: run, never read. Built by the test in
// a module of its own (GOFLAGS=-mod=mod GOPROXY=off).
//
//	go_webdav ROOT    serves the directory ROOT at /dav/ (webdav.Dir, locks in
//	                  memory: webdav.NewMemLS); prints "port N", then a line per
//	                  request as the package read it, "req METHOD PATH depth=D
//	                  if=I lock=L destination=X overwrite=O error=E" (its path
//	                  decoded, E the package's error or "none"); ends after two
//	                  minutes
package main

import (
	"fmt"
	"net"
	"net/http"
	"os"
	"time"

	"golang.org/x/net/webdav"
)

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: go_webdav ROOT")
		os.Exit(2)
	}
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		fmt.Println("listen:", err)
		os.Exit(1)
	}
	fmt.Println("port", l.Addr().(*net.TCPAddr).Port)
	h := &webdav.Handler{
		Prefix:     "/dav",
		FileSystem: webdav.Dir(os.Args[1]),
		LockSystem: webdav.NewMemLS(),
		Logger: func(r *http.Request, err error) {
			e := "none"
			if err != nil {
				e = err.Error()
			}
			fmt.Printf("req %s %q depth=%q if=%q lock=%q destination=%q overwrite=%q error=%q\n", r.Method, r.URL.Path, r.Header.Get("Depth"), r.Header.Get("If"),
				r.Header.Get("Lock-Token"), r.Header.Get("Destination"), r.Header.Get("Overwrite"), e)
		},
	}
	go func() {
		time.Sleep(2 * time.Minute)
		os.Exit(0)
	}()
	http.Serve(l, h)
}
