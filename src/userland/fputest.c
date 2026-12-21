// SPDX-License-Identifier: GPL-2.0
/*
 * MC68881 hardware FPU verification and benchmark for Radius Accelerator 16.
 * Compiled with -m68020 -m68881; avoids stdio float formatting so it links
 * cleanly against soft-float uClibc.
 */
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>

static inline double fpu_sqrt(double x)
{
	double r;
	__asm__("fsqrtx %1, %0" : "=f"(r) : "f"(x));
	return r;
}

static inline double fpu_sin(double x)
{
	double r;
	__asm__("fsinx %1, %0" : "=f"(r) : "f"(x));
	return r;
}

static inline double fpu_cos(double x)
{
	double r;
	__asm__("fcosx %1, %0" : "=f"(r) : "f"(x));
	return r;
}

static void print_fixed6(const char *label, double v)
{
	long neg = v < 0;
	double av = neg ? -v : v;
	long whole = (long)av;
	long frac = (long)((av - (double)whole) * 1000000.0 + 0.5);

	if (frac >= 1000000) {
		whole++;
		frac -= 1000000;
	}
	printf("%-18s %s%ld.%06ld\n", label, neg ? "-" : "", whole, frac);
}

static long elapsed_ms(const struct timeval *a, const struct timeval *b)
{
	return (b->tv_sec - a->tv_sec) * 1000L + (b->tv_usec - a->tv_usec) / 1000L;
}

int main(void)
{
	struct timeval t0, t1;
	volatile double sink;
	double s2, s, c, sc, pi;
	long i, ms;

	printf("MC68881 hardware FPU test\n");

	s2 = fpu_sqrt(2.0);
	print_fixed6("sqrt(2):", s2);

	s = fpu_sin(1.0);
	c = fpu_cos(1.0);
	sc = s * s + c * c;
	print_fixed6("sin^2(1)+cos^2(1):", sc);

	/* Compute pi via Nilakantha series (2000 terms) */
	pi = 3.0;
	for (i = 1; i <= 2000; i++) {
		double k = (double)(2 * i);
		double term = 4.0 / (k * (k + 1.0) * (k + 2.0));
		pi = (i & 1) ? (pi + term) : (pi - term);
	}
	print_fixed6("pi (2000 terms):", pi);

	/* Benchmark: 50,000 iterations of 4 FP ops = 200,000 FLOPs */
	gettimeofday(&t0, NULL);
	{
		double x = 1.0001;
		for (i = 0; i < 50000; i++) {
			x = x * 1.00001 + 0.00001;
			x = fpu_sqrt(x * x + 1.0) - 0.5;
		}
		sink = x;
	}
	gettimeofday(&t1, NULL);
	ms = elapsed_ms(&t0, &t1);
	if (ms < 1)
		ms = 1;
	printf("Bench (200k FLOPs): %ld ms (~%ld KFLOPS)\n", ms, 200000L / ms);
	(void)sink;
	return 0;
}
