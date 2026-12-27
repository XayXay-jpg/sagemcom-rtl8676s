/* divtest: does the RTL8676S core interlock HI/LO reads after divu/multu?
 * Linux on this board keeps wall time ~100x fast; suspected cause is mflo
 * reading a stale LO shortly after divu (kernel __div64_32 has one insn gap).
 * LO is preloaded with a marker, so a premature read shows the marker.
 * Output avoids printf/division: hex digits by shifts only.
 */
#include <unistd.h>

#define MARK 0x5a5a5a5au

static void put(const char *s)
{
	const char *e = s;
	while (*e) e++;
	write(1, s, e - s);
}

static void hex(unsigned v)
{
	char b[11] = "0x";
	int i;
	for (i = 0; i < 8; i++)
		b[2 + i] = "0123456789abcdef"[(v >> (28 - 4 * i)) & 15];
	b[10] = 0;
	put(b);
}

/* LO <- MARK, two-insn mtlo hazard cover, divu, GAP, mflo. */
#define DIVU(name, gap)							\
static unsigned name(unsigned a, unsigned b)				\
{									\
	unsigned q;							\
	__asm__ __volatile__(".set push\n.set noreorder\n.set nomacro\n" \
		"mtlo %3\nnop\nnop\n"					\
		"divu $0, %1, %2\n" gap "mflo %0\n.set pop"		\
		: "=r" (q) : "r" (a), "r" (b), "r" (MARK) : "hi", "lo");	\
	return q;							\
}
#define MULTU(name, gap)						\
static unsigned name(unsigned a, unsigned b)				\
{									\
	unsigned p;							\
	__asm__ __volatile__(".set push\n.set noreorder\n.set nomacro\n" \
		"mtlo %3\nnop\nnop\n"					\
		"multu %1, %2\n" gap "mflo %0\n.set pop"		\
		: "=r" (p) : "r" (a), "r" (b), "r" (MARK) : "hi", "lo");	\
	return p;							\
}

#define N1 "nop\n"
#define N4 N1 N1 N1 N1
#define N16 N4 N4 N4 N4
DIVU(div0, "")
DIVU(div1, N1)
DIVU(div2, N1 N1)
DIVU(div4, N4)
DIVU(div16, N16)
DIVU(div40, N16 N16 N4 N4)
MULTU(mul0, "")
MULTU(mul1, N1)
MULTU(mul4, N4)

static void row(const char *what, unsigned got, unsigned want)
{
	put(what);
	put(" = ");
	hex(got);
	put(got == want ? "  ok\n" : got == MARK ? "  STALE (no interlock)\n" : "  WRONG\n");
}

int main(void)
{
	/* volatile: the compiler must not fold the C-level checks. */
	volatile unsigned a = 1000000000u, b = 100u, c = 12345u;
	volatile unsigned long long big = 100000000000ull;
	unsigned want = 10000000u;	/* 1e9 / 100 = 0x00989680 */

	put("divtest: 1e9/100 must be 0x00989680, 12345*12345 low 0x09156cb1\n");
	row("divu gap 0 ", div0(a, b), want);
	row("divu gap 1 ", div1(a, b), want);
	row("divu gap 2 ", div2(a, b), want);
	row("divu gap 4 ", div4(a, b), want);
	row("divu gap 16", div16(a, b), want);
	row("divu gap 40", div40(a, b), want);
	row("multu gap 0", mul0(c, c), 152399025u);
	row("multu gap 1", mul1(c, c), 152399025u);
	row("multu gap 4", mul4(c, c), 152399025u);
	row("C  a/b     ", a / b, want);
	row("C  a%7     ", a % 7, 6u);
	row("C  1e11/100 (64-bit)", (unsigned)(big / 100), 1000000000u);
	return 0;
}
