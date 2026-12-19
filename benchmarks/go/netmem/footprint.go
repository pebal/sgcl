//go:build darwin

package main

/*
#include <libproc.h>
#include <sys/resource.h>

static int footprint_of(int pid, unsigned long long* phys, unsigned long long* resident, unsigned long long* peak) {
	struct rusage_info_v4 ri;
	if (proc_pid_rusage(pid, RUSAGE_INFO_V4, (rusage_info_t*)&ri) != 0) {
		return -1;
	}
	*phys = ri.ri_phys_footprint;
	*resident = ri.ri_resident_size;
	*peak = ri.ri_lifetime_max_phys_footprint;
	return 0;
}
*/
import "C"

// The memory of another process as the kernel counts it (macOS):
// phys_footprint (what Activity Monitor shows: dirty and compressed pages,
// the measure of this benchmark), the resident size, and the footprint's peak
type footprint struct {
	phys, resident, peak uint64
}

func footprintOf(pid int) footprint {
	var p, r, m C.ulonglong
	if C.footprint_of(C.int(pid), &p, &r, &m) != 0 {
		return footprint{}
	}
	return footprint{uint64(p), uint64(r), uint64(m)}
}
