// Go's side of bench_http_files (files.cpp): http.FileServer over a
// directory, GOMAXPROCS from the environment.
//
//	gofiles <directory> [address=127.0.0.1:18080]
package main

import (
	"net/http"
	"os"
)

func main() {
	addr := "127.0.0.1:18080"
	if len(os.Args) > 2 {
		addr = os.Args[2]
	}
	http.ListenAndServe(addr, http.FileServer(http.Dir(os.Args[1])))
}
