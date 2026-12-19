package main

// Go's side of the reverse proxy load test (run_proxy.sh): httputil's
// ReverseProxy to one backend (gosrv), its transport keeping as many idle
// connections a host as the module's proxy does (256; Go's default is 2),
// no proxy of the environment, as the module's default. With "hash" after
// the backend, the backends are a comma-separated list chosen by a
// consistent-hash ring written by hand (Go has none): 160 points a backend
// (FNV-1a 64 of "name#i"), the client's address hashed the same way and
// the first point at or after it, as the module's balancing::consistent_hash.
//
//	goproxy [address=:18080 [backend=http://127.0.0.1:18081[,...] [hash]]]
import (
	"hash/fnv"
	"net"
	"net/http"
	"net/http/httputil"
	"net/url"
	"os"
	"sort"
	"strconv"
	"strings"
)

type point struct {
	h uint64
	b int
}

func fnv64(s string) uint64 {
	h := fnv.New64a()
	h.Write([]byte(s))
	return h.Sum64()
}

func main() {
	addr := ":18080"
	if len(os.Args) > 1 {
		addr = os.Args[1]
	}
	backend := "http://127.0.0.1:18081"
	if len(os.Args) > 2 {
		backend = os.Args[2]
	}
	t := http.DefaultTransport.(*http.Transport).Clone()
	t.Proxy = nil
	t.MaxIdleConns = 0
	t.MaxIdleConnsPerHost = 256
	if len(os.Args) > 3 && os.Args[3] == "hash" {
		var targets []*url.URL
		var ring []point
		for i, b := range strings.Split(backend, ",") {
			u, err := url.Parse(b)
			if err != nil {
				panic(err)
			}
			targets = append(targets, u)
			for p := 0; p < 160; p++ {
				ring = append(ring, point{fnv64(b + "#" + strconv.Itoa(p)), i})
			}
		}
		sort.Slice(ring, func(i, j int) bool { return ring[i].h < ring[j].h })
		p := &httputil.ReverseProxy{
			Rewrite: func(r *httputil.ProxyRequest) {
				host, _, err := net.SplitHostPort(r.In.RemoteAddr)
				if err != nil {
					host = r.In.RemoteAddr
				}
				h := fnv64(host)
				i := sort.Search(len(ring), func(i int) bool { return ring[i].h >= h })
				if i == len(ring) {
					i = 0
				}
				r.SetURL(targets[ring[i].b])
				r.Out.Host = r.In.Host
				r.SetXForwarded()
			},
			Transport: t,
		}
		if err := http.ListenAndServe(addr, p); err != nil {
			panic(err)
		}
		return
	}
	u, err := url.Parse(backend)
	if err != nil {
		panic(err)
	}
	p := httputil.NewSingleHostReverseProxy(u)
	p.Transport = t
	if err := http.ListenAndServe(addr, p); err != nil {
		panic(err)
	}
}
