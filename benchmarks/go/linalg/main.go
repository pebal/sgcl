// Same shape as benchmarks/math/linalg.cpp: gonum (gonum.org/v1/gonum:
// mat, stat/distuv, optimize, integrate; pure Go) under the names
// bench_linalg gives its cases.
//   linalg <case> [n] [m]
//
// gemm (mat.Dense.Mul), gemv (MulVec), dot (floats.Dot), lu (LU.Factorize
// + SolveVecTo), chol (Cholesky.Factorize + SolveVecTo), inv (Dense.Inverse),
// qr (QR.Factorize), lstsq (Dense.Solve of m × n, QR), svd (SVD.Factorize
// thin with U and V), eigh (EigenSym.Factorize with vectors), eig
// (Eigen.Factorize with right vectors); nquant (distuv.Normal.Quantile),
// gammap (mathext.GammaIncReg), betainc (mathext.RegIncBeta), tcdf
// (distuv.StudentsT.CDF), ttest (stat.MeanStdDev and the t cdf), quad
// (integrate/quad.Fixed with Legendre of 21 points: gonum has no adaptive
// quadrature); binom (distuv.Binomial.CDF); lbfgs (optimize.LBFGS) and
// nm (optimize.NelderMead) on the same Rosenbrock problems from the same
// start; brent, lm and ode have no gonum equivalent.
//
// Each op is repeated, doubling the count, until a run takes half a
// second; prints nanoseconds per operation and the peak resident memory.
package main

import (
	"fmt"
	"math"
	"math/rand/v2"
	"os"
	"runtime"
	"runtime/debug"
	"strconv"
	"syscall"
	"time"

	"gonum.org/v1/gonum/floats"
	"gonum.org/v1/gonum/integrate/quad"
	"gonum.org/v1/gonum/mat"
	"gonum.org/v1/gonum/mathext"
	"gonum.org/v1/gonum/optimize"
	"gonum.org/v1/gonum/stat"
	"gonum.org/v1/gonum/stat/distuv"
)

var sink float64

func randomDense(r, c int, seed uint64) *mat.Dense {
	g := rand.New(rand.NewPCG(seed, 1))
	d := make([]float64, r*c)
	for i := range d {
		d[i] = g.NormFloat64()
	}
	return mat.NewDense(r, c, d)
}

func randomVec(n int, seed uint64) []float64 {
	g := rand.New(rand.NewPCG(seed, 2))
	d := make([]float64, n)
	for i := range d {
		d[i] = g.NormFloat64()
	}
	return d
}

// BENCH_ONCE set: one call only, the collector off (GOGC=off is set by
// the caller too), and the growth of the peak resident memory it caused
var once = os.Getenv("BENCH_ONCE") != ""
var onceMB float64

func measure(f func(count int)) float64 {
	if once {
		// the goroutines of a parallel product started first (their
		// stacks are not the call's memory)
		var w mat.Dense
		w.Mul(randomDense(200, 200, 9), randomDense(200, 200, 10))
		sink = w.At(0, 0)
		runtime.GC()
		debug.SetGCPercent(-1)
		before := peakMB()
		t0 := time.Now()
		f(1)
		s := time.Since(t0).Seconds()
		onceMB = peakMB() - before
		return s * 1e9
	}
	f(1)
	count := 1
	for {
		t0 := time.Now()
		f(count)
		s := time.Since(t0).Seconds()
		if s > 0.5 || count > 1<<40 {
			return s * 1e9 / float64(count)
		}
		count *= 2
	}
}

func peakMB() float64 {
	var u syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &u)
	return float64(u.Maxrss) / (1024 * 1024)
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: linalg <case> [n] [m]")
		os.Exit(1)
	}
	op := os.Args[1]
	n := 100
	if len(os.Args) > 2 {
		n, _ = strconv.Atoi(os.Args[2])
	}
	m := n
	if len(os.Args) > 3 {
		m, _ = strconv.Atoi(os.Args[3])
	}
	ns := -1.0
	switch op {
	case "gemm":
		a, b := randomDense(n, n, 1), randomDense(n, n, 2)
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				var r mat.Dense
				r.Mul(a, b)
				sink = r.At(0, 0)
			}
		})
	case "gemv":
		a := randomDense(n, n, 1)
		x := mat.NewVecDense(n, randomVec(n, 2))
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				var y mat.VecDense
				y.MulVec(a, x)
				sink = y.AtVec(0)
			}
		})
	case "dot":
		x, y := randomVec(n, 1), randomVec(n, 2)
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				sink = floats.Dot(x, y)
			}
		})
	case "lu":
		a := randomDense(n, n, 1)
		b := mat.NewVecDense(n, randomVec(n, 2))
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				var f mat.LU
				f.Factorize(a)
				var x mat.VecDense
				f.SolveVecTo(&x, false, b)
				sink = x.AtVec(0)
			}
		})
	case "chol":
		g := randomDense(n, n, 1)
		var s mat.SymDense
		s.SymOuterK(1, g)
		for i := 0; i < n; i++ {
			s.SetSym(i, i, s.At(i, i)+float64(n))
		}
		b := mat.NewVecDense(n, randomVec(n, 2))
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				var f mat.Cholesky
				f.Factorize(&s)
				var x mat.VecDense
				f.SolveVecTo(&x, b)
				sink = x.AtVec(0)
			}
		})
	case "inv":
		a := randomDense(n, n, 1)
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				var r mat.Dense
				r.Inverse(a)
				sink = r.At(0, 0)
			}
		})
	case "qr":
		a := randomDense(m, n, 1)
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				var f mat.QR
				f.Factorize(a)
				sink = f.Cond()
			}
		})
	case "lstsq":
		a := randomDense(m, n, 1)
		b := mat.NewDense(m, 1, randomVec(m, 2))
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				var x mat.Dense
				x.Solve(a, b)
				sink = x.At(0, 0)
			}
		})
	case "svd":
		a := randomDense(m, n, 1)
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				var f mat.SVD
				f.Factorize(a, mat.SVDThin)
				sink = f.Values(nil)[0]
			}
		})
	case "eigh":
		g := randomDense(n, n, 1)
		s := mat.NewSymDense(n, nil)
		for i := 0; i < n; i++ {
			for j := i; j < n; j++ {
				s.SetSym(i, j, g.At(i, j)+g.At(j, i))
			}
		}
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				var f mat.EigenSym
				f.Factorize(s, true)
				sink = f.Values(nil)[0]
			}
		})
	case "eig":
		a := randomDense(n, n, 1)
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				var f mat.Eigen
				f.Factorize(a, mat.EigenRight)
				sink = real(f.Values(nil)[0])
			}
		})
	case "nquant":
		d := distuv.Normal{Mu: 0, Sigma: 1}
		ns = measure(func(c int) {
			p := 0.0
			for i := 0; i < c; i++ {
				p += 0.6180339887498949
				if p >= 1 {
					p -= 1
				}
				sink = d.Quantile(p*0.999998 + 1e-6)
			}
		})
	case "gammap":
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				a := 0.5 + float64(i%64)*1.7
				x := 0.25 + float64(i%37)*2.3
				sink = mathext.GammaIncReg(a, x)
			}
		})
	case "betainc":
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				a := 0.5 + float64(i%31)*1.3
				b := 0.7 + float64(i%17)*2.1
				x := (float64(i%97) + 0.5) / 97
				sink = mathext.RegIncBeta(a, b, x)
			}
		})
	case "tcdf":
		d := distuv.StudentsT{Mu: 0, Sigma: 1, Nu: 5}
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				sink = d.CDF(-6 + float64(i%1201)*0.01)
			}
		})
	case "ttest":
		x := randomVec(n, 1)
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				mean, sd := stat.MeanStdDev(x, nil)
				t := mean / (sd / math.Sqrt(float64(n)))
				d := distuv.StudentsT{Mu: 0, Sigma: 1, Nu: float64(n - 1)}
				sink = 2 * d.CDF(-math.Abs(t))
			}
		})
	case "binom":
		trials := 1e9
		if len(os.Args) > 2 {
			trials, _ = strconv.ParseFloat(os.Args[2], 64)
		}
		d := distuv.Binomial{N: trials, P: 0.5}
		sd := math.Sqrt(trials * 0.25)
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				sink = d.CDF(math.Floor(trials*0.5 + sd*(float64(i%61)*0.1-3.0)))
			}
		})
	case "lbfgs", "nm":
		vars := n
		if op == "nm" {
			vars = 2
		}
		f := func(x []float64) float64 {
			v := 0.0
			for i := 0; i+1 < len(x); i += 2 {
				a := 10 * (x[i+1] - x[i]*x[i])
				b := 1 - x[i]
				v += a*a + b*b
			}
			return v
		}
		g := func(gr, x []float64) {
			for i := 0; i+1 < len(x); i += 2 {
				a := 10 * (x[i+1] - x[i]*x[i])
				b := 1 - x[i]
				gr[i] = -40*x[i]*a - 2*b
				gr[i+1] = 20 * a
			}
		}
		x0 := make([]float64, vars)
		for i := range x0 {
			if i%2 == 1 {
				x0[i] = 1
			} else {
				x0[i] = -1.2
			}
		}
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				p := optimize.Problem{Func: f, Grad: g}
				var method optimize.Method = &optimize.LBFGS{}
				if op == "nm" {
					p.Grad = nil
					method = &optimize.NelderMead{}
				}
				r, err := optimize.Minimize(p, x0, nil, method)
				if err != nil {
					panic(err)
				}
				sink = r.F
			}
		})
	case "quad":
		ns = measure(func(c int) {
			for i := 0; i < c; i++ {
				sink = quad.Fixed(func(x float64) float64 { return math.Exp(-x * x) }, -3, 3, 21, quad.Legendre{}, 0)
			}
		})
	}
	if ns < 0 {
		fmt.Fprintf(os.Stderr, "linalg: no gonum case %s\n", op)
		os.Exit(1)
	}
	if once {
		fmt.Printf("go op=%s n=%d m=%d once ns=%.1f call_peak_mb=%.2f\n", op, n, m, ns, onceMB)
	} else {
		fmt.Printf("go op=%s n=%d m=%d ns/op=%.1f peak_mb=%.1f\n", op, n, m, ns, peakMB())
	}
}
