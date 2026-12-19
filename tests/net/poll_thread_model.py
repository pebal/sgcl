#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The model of a plain thread's wait for a descriptor in a kernel queue of its
# own (src/async/thread_wait.cpp; DESIGN 1443, 1452): every interleaving of its
# steps enumerated, with the kernel as kqueue(2) gives it. A script, not a
# test of ctest: its two largest cases take about 13 minutes and 11 GB each.
"""The model of the thread's wait with two registered threads, every interleaving enumerated.

The design (src/async/thread_wait.cpp): of the plain threads that wait for one direction of one descriptor, at most
LIMIT (two, the constant Registered) have the number registered in their own kernel queues, by edges, each registration
kept by its thread between its waits; they stand first on the slot's list. A thread that joins and finds fewer than two
registered goes first and is registered (its kept registration, or the one its blocking call adds); one that finds two
goes last, takes its kept registration out and sleeps on its user event. A thread that leaves hands the registration on
(adds it, by edges, in the first record's queue, or nudges that thread to add it) only when no registered record is
left on the list. The thread handed a registration keeps it as its own from the end of that wait. Close, deadline and
stop: the slot's interrupt (the list taken whole under the lock, a trigger a thread).

The steps against the code (thread_wait, src/async/thread_wait.cpp): try, the caller's call answering EAGAIN; w1, the
wait's start (the generation read); w2, the wait's hold of the descriptor (Operation, refused under the closing bit);
w4, kept_now; w5, join; w6, the look at the causes after the publication (changed); w7, the changes of the blocking
call (the number added when the record is registered and its queue does not keep it); w7b, what the blocked call
retrieves; w7c, look (what a user event woke the record for); w8, leave (the handover); w9, the adoption of a
registration handed on (thread_kept) and settle; w10, the wait's end and the hold's release.

The processes: W plain threads (a try; when it reads a byte the thread either ends, a reader that never comes back, or
tries again; on EAGAIN the wait above), a writer of 1 or 2 bytes, movers (a deadline moved or the reactor stopped: the
cause stored, then the slot's interrupt) and a closer (the closing bit with the close's own hold, the interrupt, the
release; the ::close by the last hold). Every step is one atomic action of the design: a critical section of the
slot's lock; one sequentially consistent load or store outside it; one effect of a system call (the registration a
kevent call applies and what it retrieves are two steps). States are taken up to the threads' renaming.

The kernel, as kqueue(2) gives it: a registration by edges is set by the filter's run at its (initial) registration
when there is something to read (P1) and by every later write; a retrieval resets it (P3); it is returned only with
something to read at the retrieval (P4); added again it keeps what it had (N5); a delete takes it out (P9); the number's
close takes it out of every queue (P5). A user event triggered once or more is retrieved once. A call returns any
non-empty part of what is pending.

Checked in every reachable state:
  L  a list that is not empty has a registered record (registered, or on its way to it: handed on, nudged, joining);
  H  at most LIMIT records of the list are registered, and only they have the number in their queues;
  O  the registered records stand first on the list;
  T  a trigger is sent only to a record on the list;
  S  no user event is retrieved that names nothing of the wait;
  C  no registration is made after the number's ::close, and the ::close runs with no wait inside its hold;
at the end of every wait:
  I  no trigger of the thread's queue is pending and its record is off the list;
  R  the thread's queue holds the number's registration exactly when the thread knows it keeps one;
in every final state (no process can step):
  F  no thread is blocked in its wait with a byte to read, with the cause moved since its wait began, or with the
     descriptor closing: no wake lost, no waiter left behind.

Running it (python3, the standard library alone):
  python3 tests/net/poll_thread_model.py --quick
      the small cases: 2 and 3 threads, 1 and 2 bytes, a mover or a closer or neither, the handover as an add and as
      a nudge (24 cases, 6.1 million states, the largest 1.9 million; about 3 minutes and 1.1 GB)
  python3 tests/net/poll_thread_model.py
      the 32 cases, a mover and a closer together among them, under a cap of 6 million states a case: the two largest
      (3 threads, 2 bytes, a mover and a closer) stop at the cap (a CAP line) and are run alone:
  python3 tests/net/poll_thread_model.py --only 3,2,1,1,give --cap 25000000
  python3 tests/net/poll_thread_model.py --only 3,2,1,1,nudge --cap 25000000
      21 060 501 and 21 888 967 states, about 13 minutes and 11 GB each (DESIGN 1450); --only takes
      threads,bytes,movers,closer,handover
  python3 tests/net/poll_thread_model.py --mutate NAME [--quick]
      a step of the design taken out, which a case must find (the run stops at the first case that does): no-promote
      (the handover dropped: L, F), no-takeout (the join behind two without its delete: H), no-adopt (a registration
      handed on not remembered: H, R), join-last (a registered record joined at the list's end: O), wake-left (a
      wake sent to a thread that left: I, S), and the steps of DESIGN 1443 the design keeps: no-look, weak-publish
      (the length published after the look), no-settle, trigger-after-lock, no-hold.
Exit status 0 when no case finds a violation, 1 when one does. Four threads (two sleepers behind two registered) are
beyond what this script enumerates: the handover reads the list's first record alone, so a second sleeper adds no
step, an argument, not a run.
"""
import sys
from collections import deque
from itertools import permutations

LIMIT = 2
CAP = int(sys.argv[sys.argv.index('--cap') + 1]) if '--cap' in sys.argv else 6000000
INSIDE = ('w2', 'w4', 'w5', 'w6', 'w7', 'w7b', 'w7c')   # a wait between its start (the generation read) and its leave
MUTATIONS = ('none', 'no-promote', 'no-takeout', 'no-adopt', 'no-look', 'weak-publish', 'no-settle',
             'trigger-after-lock', 'no-hold', 'join-last', 'wake-left')

# a waiter: indices
PC, G0, KB, LISTED, HEAD, TAKEN, GIVEN, NUDGED, HL, REGD, USERS, FIRED, REG, ACT, USER, PEND = range(16)
W0 = ('try', False, False, False, False, False, False, False, False, False, 0, False, False, False, False, False)


def run(nwaiters, writes, movers, closer, promote, mutate, may_end=True):
    # state: (waiters, order, count, gen, closing, holders, closed, data, wr, mv, cl, late)
    #   late: triggers owed after the lock (mutation trigger-after-lock): a tuple of waiter ids
    s0 = (tuple(W0 for _ in range(nwaiters)), (), 0, 0, False, 0, False, 0, writes, tuple('set' for _ in range(movers)), 'set' if closer else 'end', ())
    violations = {}

    def bad(code, st, why):
        violations.setdefault(code, (why, st))

    def setw(ws, i, **kw):
        w = list(ws[i])
        for k, v in kw.items():
            w[globals()[k]] = v
        return ws[:i] + (tuple(w),) + ws[i + 1:]

    def close_number(ws):
        return tuple(tuple(False if j in (REG, ACT) else v for j, v in enumerate(w)) for w in ws)

    def take_list(st, after_lock):
        ws, order, count, gen, closing, holders, closed, data, wr, mv, cl, late = st
        for j in order:
            ws = setw(ws, j, LISTED=False, TAKEN=True, USER=ws[j][USER] or not after_lock)
        return ws, (), 0, late + (order if after_lock else ())

    def succ(st):
        ws, order, count, gen, closing, holders, closed, data, wr, mv, cl, late = st
        out = []

        def emit(ws2=None, **kw):
            d = dict(ws=ws, order=order, count=count, gen=gen, closing=closing, holders=holders, closed=closed, data=data, wr=wr, mv=mv, cl=cl, late=late)
            if ws2 is not None:
                d['ws'] = ws2
            d.update(kw)
            out.append((d['ws'], d['order'], d['count'], d['gen'], d['closing'], d['holders'], d['closed'], d['data'], d['wr'], d['mv'], d['cl'], d['late']))

        # the writer: a byte, and every registration by edges set
        if wr > 0 and not closed:
            emit(tuple(tuple(True if (j == ACT and w[REG]) else v for j, v in enumerate(w)) for w in ws), data=data + 1, wr=wr - 1)
        elif wr > 0:
            emit(wr=0)
        # triggers sent after the lock was given up (mutation)
        if late:
            j = late[0]
            if not ws[j][LISTED] and ws[j][PC] in ('try', 'end'):
                bad('T', st, 'a trigger sent to a thread outside its wait')
            emit(setw(ws, j, USER=True), late=late[1:])
        # movers
        for m, pc in enumerate(mv):
            if pc == 'set':   # the cause's store: seen by the look of every wait begun before it
                emit(tuple(tuple(True if (j == G0 and w[PC] in INSIDE) else v for j, v in enumerate(w)) for w in ws), mv=mv[:m] + ('look',) + mv[m + 1:])
            elif pc == 'look':
                emit(mv=mv[:m] + ('take' if count else 'end',) + mv[m + 1:])
            elif pc == 'take':
                ws2, order2, count2, late2 = take_list(st, mutate == 'trigger-after-lock')
                emit(ws2, order=order2, count=count2, late=late2, mv=mv[:m] + ('end',) + mv[m + 1:])
        # the closer
        if cl == 'set':
            emit(closing=True, holders=holders + 1, cl='look')
        elif cl == 'look':
            emit(cl='take' if count else 'rel')
        elif cl == 'take':
            ws2, order2, count2, late2 = take_list(st, mutate == 'trigger-after-lock')
            emit(ws2, order=order2, count=count2, late=late2, cl='rel')
        elif cl == 'rel':
            if holders == 1:
                if any(w[PC] in ('w4', 'w5', 'w6', 'w7', 'w7b', 'w7c', 'w8', 'w9', 'w10') for w in ws) and mutate != 'no-hold':
                    bad('C', st, 'the ::close with a wait inside its hold')
                emit(close_number(ws), holders=0, closed=True, cl='end')
            else:
                emit(holders=holders - 1, cl='end')
        # the waiters
        for i, w in enumerate(ws):
            pc = w[PC]
            if pc == 'try':
                if closing or closed:
                    emit(setw(ws, i, PC='end'))
                elif data > 0:
                    emit(setw(ws, i, PC='try'), data=data - 1)
                    if may_end:
                        emit(setw(ws, i, PC='end'), data=data - 1)   # a reader that never comes back
                else:
                    emit(setw(ws, i, PC='w1'))
            elif pc == 'w1':
                emit(setw(ws, i, PC='end' if closing else 'w2', G0=False))
            elif pc == 'w2':   # the wait's hold, refused under the closing bit
                if mutate == 'no-hold':
                    emit(setw(ws, i, PC='w4'))
                elif closing:
                    emit(setw(ws, i, PC='end'))
                else:
                    emit(setw(ws, i, PC='w4'), holders=holders + 1)
            elif pc == 'w4':   # the thread's kept registration looked at (one number, one direction here)
                emit(setw(ws, i, PC='w5', TAKEN=False, GIVEN=False, NUDGED=False, USERS=0, FIRED=False, HL=False, REGD=False))
            elif pc == 'w5':   # the join, under the lock
                registered = 0
                for j in order:
                    if not ws[j][HEAD] or registered == LIMIT:
                        break
                    registered += 1
                if registered < LIMIT and mutate != 'join-last':
                    ws2 = setw(ws, i, LISTED=True, HEAD=True, HL=True, REGD=w[KB])
                    order2 = (i,) + order
                elif registered < LIMIT:
                    ws2 = setw(ws, i, LISTED=True, HEAD=True, HL=True, REGD=w[KB])
                    order2 = order + (i,)
                else:
                    if w[KB] and mutate != 'no-takeout':
                        ws2 = setw(ws, i, LISTED=True, HEAD=False, HL=False, REGD=False, KB=False, REG=False, ACT=False)
                    else:
                        ws2 = setw(ws, i, LISTED=True, HEAD=False, HL=False, REGD=False)
                    order2 = order + (i,)
                if mutate == 'weak-publish':
                    emit(setw(ws2, i, PC='w6', PEND=True), order=order2)
                else:
                    emit(setw(ws2, i, PC='w6'), order=order2, count=len(order2))
            elif pc == 'w6':   # the look at the causes, after the publication
                seen = (closing or w[G0]) and mutate != 'no-look'
                emit(setw(ws, i, PC='w8' if seen else 'w7'))
            elif pc == 'w7' and w[PEND]:   # the mutation's late publication: the length stored after the look
                emit(setw(ws, i, PEND=False), count=len(order))
            elif pc == 'w7':   # the blocking call's changes
                if w[HL] and not w[REGD]:
                    if closed:
                        bad('C', st, 'a registration made after the ::close')
                    emit(setw(ws, i, PC='w7b', REGD=True, KB=True, REG=True, ACT=(w[ACT] if w[REG] else data > 0)))
                else:
                    if w[HL] and w[REGD] and not closed and not w[REG]:
                        bad('K', st, 'a thread believes its queue keeps the registration, and it is not there')
                    emit(setw(ws, i, PC='w7b'))
            elif pc == 'w7b':   # what the blocked call retrieves
                fd = w[REG] and w[ACT] and data > 0
                if fd:
                    emit(setw(ws, i, PC='w8', ACT=False, FIRED=True))
                if w[USER]:
                    emit(setw(ws, i, PC='w7c', USER=False, USERS=w[USERS] + 1))
                if fd and w[USER]:
                    emit(setw(ws, i, PC='w8', ACT=False, FIRED=True, USER=False, USERS=w[USERS] + 1))
            elif pc == 'w7c':   # under the lock: what the user event woke the record for
                if w[TAKEN]:
                    emit(setw(ws, i, PC='w8'))
                elif w[NUDGED] and not w[HL]:
                    emit(setw(ws, i, PC='w7', HL=True))
                else:
                    bad('S', st, 'a user event that names nothing of the wait')
                    emit(setw(ws, i, PC='w7b'))
            elif pc == 'w8':   # the leave, under the lock
                ws2, order2, count2 = ws, order, count
                if w[LISTED]:
                    order2 = tuple(j for j in order if j != i)
                    count2 = len(order2)
                    ws2 = setw(ws2, i, LISTED=False)
                    if order2 and not ws2[order2[0]][HEAD] and mutate != 'no-promote':
                        f = order2[0]
                        if promote == 'give':
                            if closed:
                                bad('C', st, 'a registration handed on after the ::close')
                            ws2 = setw(ws2, f, HEAD=True, GIVEN=True, REG=True, ACT=(ws2[f][ACT] if ws2[f][REG] else data > 0))
                        else:
                            ws2 = setw(ws2, f, HEAD=True, NUDGED=True, USER=True)
                ws2 = setw(ws2, i, PC='w9')
                if mutate == 'wake-left' and w[LISTED]:
                    ws2 = setw(ws2, i, USER=True)   # a wake sent to the thread as it leaves, which no count of its wait knows of
                emit(ws2, order=order2, count=count2)
            elif pc == 'w9':   # after the leave: the registration handed on is the thread's kept one; the settling read
                kb = w[KB] or (w[GIVEN] and mutate != 'no-adopt')
                sent = (1 if w[TAKEN] else 0) + (1 if w[NUDGED] else 0)
                if w[USERS] < sent and mutate != 'no-settle':
                    # the queue read once without waiting: the trigger, and the number's event when it is there
                    act = w[ACT] and not (w[REG] and data > 0)
                    emit(setw(ws, i, PC='w10', KB=kb, USER=False, ACT=act))
                    if w[REG] and w[ACT] and data > 0:
                        emit(setw(ws, i, PC='w10', KB=kb, USER=False))   # the call returned the trigger alone
                else:
                    emit(setw(ws, i, PC='w10', KB=kb))
            elif pc == 'w10':   # the wait's end: the answer by the causes, the hold let go of
                if w[USER] or w[LISTED]:
                    bad('I', st, 'a trigger pending, or the record listed, at the wait\'s end')
                if not closed and w[REG] != w[KB]:
                    bad('R', st, 'the queue holds a registration the thread does not know of, or lacks the one it keeps')
                clean = dict(G0=False, HEAD=False, TAKEN=False, GIVEN=False, NUDGED=False, HL=False, REGD=False, USERS=0, FIRED=False, PEND=False)
                if mutate == 'no-hold':
                    emit(setw(ws, i, PC='end' if closing else 'try', **clean))
                elif closing and holders == 1:
                    emit(setw(close_number(ws), i, PC='end', **clean), holders=0, closed=True)
                else:
                    emit(setw(ws, i, PC='end' if closing else 'try', **clean), holders=holders - 1)
        return out

    def check(st):
        ws, order, count, gen, closing, holders, closed, data, wr, mv, cl, late = st
        heads = [j for j in order if ws[j][HEAD]]
        if order and not heads:
            bad('L', st, 'a list with no registered record')
        if len(heads) > LIMIT:
            bad('H', st, 'more registered records than the limit')
        for j in order:
            if not ws[j][HEAD] and ws[j][REG] and ws[j][PC] not in ('w5',):
                bad('H', st, 'a record behind the registered ones has the number in its queue')
        if any(ws[a][HEAD] and not ws[b][HEAD] for x, b in enumerate(order) for a in order[x + 1:]):
            bad('O', st, 'a registered record behind one that is not')

    perms = list(permutations(range(nwaiters)))

    def canon(st):
        ws, order, count, gen, closing, holders, closed, data, wr, mv, cl, late = st
        best = None
        for p in perms:   # p[new] = old
            inv = [0] * nwaiters
            for new, old in enumerate(p):
                inv[old] = new
            c = (tuple(ws[old] for old in p), tuple(inv[j] for j in order), tuple(inv[j] for j in late))
            if best is None or c < best:
                best = c
        return (best[0], best[1], count, gen, closing, holders, closed, data, wr, tuple(sorted(mv)), cl, best[2])

    seen = {s0}
    todo = deque([s0])
    finals = 0
    while todo:
        st = todo.popleft()
        check(st)
        nxt = succ(st)
        if not nxt:
            finals += 1
            ws, order, count, gen, closing, holders, closed, data, wr, mv, cl, late = st
            for w in ws:
                if w[PC] != 'end' and w[PC] != 'w7b':
                    bad('F', st, 'a thread stopped outside its block')
                if w[PC] == 'w7b' and (data > 0 or w[G0] or closing):
                    bad('F', st, 'a thread left blocked with a byte to read, a cause moved or the descriptor closing')
        for n in nxt:
            n = canon(n)
            if n not in seen:
                seen.add(n)
                todo.append(n)
        if len(seen) > CAP:
            bad('CAP', st, 'more states than the cap')
            break
    return len(seen), finals, violations


def main():
    mutate = 'none'
    quick = '--quick' in sys.argv
    if '--mutate' in sys.argv:
        mutate = sys.argv[sys.argv.index('--mutate') + 1]
    assert mutate in MUTATIONS, mutate
    cases = []
    for promote in ('give', 'nudge'):
        for nw in (2, 3):
            for writes in (1, 2):
                for movers, closer in ((0, False), (1, False), (0, True), (1, True)) if not quick else ((0, False), (1, False), (0, True)):
                    cases.append((nw, writes, movers, closer, promote))
    if '--only' in sys.argv:   # one case: threads,writes,movers,closer,handover
        o = sys.argv[sys.argv.index('--only') + 1].split(',')
        cases = [(int(o[0]), int(o[1]), int(o[2]), o[3] == '1', o[4])]
    total = 0
    found = {}
    for nw, writes, movers, closer, promote in cases:
        n, finals, v = run(nw, writes, movers, closer, promote, mutate)
        total += n
        if mutate != 'none' and not v:
            continue   # a mutation's run prints the cases that find it
        print(f'threads={nw} writes={writes} movers={movers} closer={int(closer)} handover={promote} mutate={mutate}: states={n} finals={finals} '
              + ('ok' if not v else 'VIOLATED ' + ','.join(sorted(v))), flush=True)
        for code, (why, st) in v.items():
            found.setdefault(code, why)
        if mutate != 'none' and v:
            break   # found: enough
    print(f'total: cases={len(cases)} states={total} mutate={mutate} ' + ('no violation' if not found else 'violations: ' + '; '.join(f'{c}: {w}' for c, w in sorted(found.items()))))
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main())
