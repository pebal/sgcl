//go:build !darwin

package main

import (
	"fmt"
	"os"
	"strconv"
	"strings"
)

// The memory of another process where there is no phys_footprint (Linux):
// the resident size from /proc for both, VmHWM for the peak
type footprint struct {
	phys, resident, peak uint64
}

func footprintOf(pid int) footprint {
	b, err := os.ReadFile(fmt.Sprintf("/proc/%d/status", pid))
	if err != nil {
		return footprint{}
	}
	var f footprint
	for _, line := range strings.Split(string(b), "\n") {
		fields := strings.Fields(line)
		if len(fields) < 2 {
			continue
		}
		v, _ := strconv.ParseUint(fields[1], 10, 64)
		switch fields[0] {
		case "VmRSS:":
			f.resident = v << 10
			f.phys = v << 10
		case "VmHWM:":
			f.peak = v << 10
		}
	}
	return f
}
