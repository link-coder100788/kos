// kos_syscall (see syscall.h): sets x16 to the sub-command, then runs
// `svc #nr`. The syscall number is part of the svc instruction itself (the
// kernel reads it from ESR), so there's one svc per number, picked by
// comparing. tcc's assembler can't write svc, so each is spelled as its
// encoding: 0xd4000001 with the number in bits 5..20. (A plain .s, so no
// C preprocessor: the encoding is written out at each one.)

.text
.global kos_syscall
kos_syscall:
    mov x16, x5
    subs xzr, x6, #0
    beq 0f
    subs xzr, x6, #1
    beq 1f
    subs xzr, x6, #2
    beq 2f
    subs xzr, x6, #3
    beq 3f
    subs xzr, x6, #4
    beq 4f
    subs xzr, x6, #5
    beq 5f
    subs xzr, x6, #6
    beq 6f
    subs xzr, x6, #7
    beq 7f
    subs xzr, x6, #8
    beq 8f
    subs xzr, x6, #9
    beq 9f
    subs xzr, x6, #10
    beq 10f
    subs xzr, x6, #11
    beq 11f
    subs xzr, x6, #12
    beq 12f
    subs xzr, x6, #13
    beq 13f
    subs xzr, x6, #14
    beq 14f
    subs xzr, x6, #15
    beq 15f
    subs xzr, x6, #16
    beq 16f
    subs xzr, x6, #17
    beq 17f
    subs xzr, x6, #18
    beq 18f
    movn x0, #0      // x0 = -1: no such syscall
    ret
0:  .int 0xd4000001 + (0 << 5)
    ret
1:  .int 0xd4000001 + (1 << 5)
    ret
2:  .int 0xd4000001 + (2 << 5)
    ret
3:  .int 0xd4000001 + (3 << 5)
    ret
4:  .int 0xd4000001 + (4 << 5)
    ret
5:  .int 0xd4000001 + (5 << 5)
    ret
6:  .int 0xd4000001 + (6 << 5)
    ret
7:  .int 0xd4000001 + (7 << 5)
    ret
8:  .int 0xd4000001 + (8 << 5)
    ret
9:  .int 0xd4000001 + (9 << 5)
    ret
10:  .int 0xd4000001 + (10 << 5)
    ret
11:  .int 0xd4000001 + (11 << 5)
    ret
12:  .int 0xd4000001 + (12 << 5)
    ret
13:  .int 0xd4000001 + (13 << 5)
    ret
14:  .int 0xd4000001 + (14 << 5)
    ret
15:  .int 0xd4000001 + (15 << 5)
    ret
16:  .int 0xd4000001 + (16 << 5)
    ret
17:  .int 0xd4000001 + (17 << 5)
    ret
18:  .int 0xd4000001 + (18 << 5)
    ret
