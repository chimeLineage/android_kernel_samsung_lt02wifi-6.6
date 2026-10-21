// SPDX-License-Identifier: GPL-2.0-only
/*
 * memdump: writes LENGTH bytes of physical memory from ADDRESS to stdout,
 * mapped through /dev/mem. For the framebuffer the panel scans on the 6.6
 * (0x17000000, outside System RAM): /dev/mem's read() only reaches lowmem
 * RAM on ARM and fails there with EFAULT, mmap2 maps any address. Read only,
 * one mapping of the whole range; ADDRESS is page aligned, LENGTH a multiple
 * of 4 KiB. lt02/tools/fb-png.py turns a framebuffer dump into a PNG.
 *
 * Every word is loaded here, in user mode, into a buffer that write() then
 * takes: a hole in a register block (0xd401e018, MFPR page, U1 of 21/10)
 * answers with an external abort, which in user mode is a SIGBUS for this
 * process. Handing the mapping to write() made the kernel take the abort in
 * copy_from_user, an Oops and a panic. Registers still belong to regread.
 *
 * usage: memdump 0xADDRESS 0xLENGTH > file    (exit 1 on any failure)
 *
 * No libc, raw ARM EABI system calls, like regread.c:
 * clang --target=armv7a-linux-gnueabihf -marm -O2 -ffreestanding
 *       -fno-stack-protector -nostdlib -static -fuse-ld=lld -o memdump memdump.c
 */

#define NR_exit		1
#define NR_write	4
#define NR_open		5
#define NR_munmap	91
#define NR_mmap2	192
#define O_RDONLY	0
#define O_SYNC		04010000
#define PROT_READ	1
#define MAP_SHARED	1

static long sys6(long nr, long a, long b, long c, long d, long e, long f)
{
	register long r0 __asm__("r0") = a;
	register long r1 __asm__("r1") = b;
	register long r2 __asm__("r2") = c;
	register long r3 __asm__("r3") = d;
	register long r4 __asm__("r4") = e;
	register long r5 __asm__("r5") = f;
	register long r7 __asm__("r7") = nr;

	__asm__ volatile("svc #0"
			 : "+r"(r0)
			 : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7)
			 : "memory");
	return r0;
}

static long sys(long nr, long a, long b, long c)
{
	return sys6(nr, a, b, c, 0, 0, 0);
}

static void err(const char *s)
{
	unsigned int n = 0;

	while (s[n])
		n++;
	sys(NR_write, 2, (long)s, n);
}

static void fail(const char *what, const char *arg)
{
	err("memdump: ");
	err(what);
	err(arg);
	err("\n");
	sys(NR_exit, 1, 0, 0);
}

/* "0x" and 1 to 8 lowercase hex digits, nothing after; 0 when not */
static int parse_hex(const char *s, unsigned long *v)
{
	int n = 0;

	if (s[0] != '0' || s[1] != 'x')
		return 0;
	*v = 0;
	for (s += 2; *s; s++, n++) {
		if (n == 8)
			return 0;
		if (*s >= '0' && *s <= '9')
			*v = *v << 4 | (unsigned long)(*s - '0');
		else if (*s >= 'a' && *s <= 'f')
			*v = *v << 4 | (unsigned long)(*s - 'a' + 10);
		else
			return 0;
	}
	return n;
}

static unsigned long buf[16384];	/* 64 KiB */

/* whole buffers from the mapping to stdout, each word loaded here first */
static void copy_out(long map, unsigned long len, const char *arg)
{
	const volatile unsigned long *src = (const volatile unsigned long *)map;
	unsigned long done, chunk, i, sent;
	long n;

	for (done = 0; done < len; done += chunk) {
		chunk = len - done < sizeof(buf) ? len - done : sizeof(buf);
		for (i = 0; i < chunk / 4; i++)
			buf[i] = src[done / 4 + i];
		for (sent = 0; sent < chunk; sent += (unsigned long)n) {
			n = sys(NR_write, 1, (long)buf + (long)sent, (long)(chunk - sent));
			if (n <= 0)
				fail("write to stdout failed at ", arg);
		}
	}
}

void memdump_main(long *sp)
{
	long argc = sp[0];
	char **argv = (char **)(sp + 1);
	unsigned long addr, len;
	long mem, map;

	if (argc != 3)
		fail("usage: memdump 0xADDRESS 0xLENGTH", "");
	if (!parse_hex(argv[1], &addr) || (addr & 0xfff))
		fail("not a page aligned 0xADDRESS: ", argv[1]);
	if (!parse_hex(argv[2], &len) || !len || (len & 0xfff) || addr + len < addr)
		fail("not a 0xLENGTH in whole pages: ", argv[2]);
	mem = sys(NR_open, (long)"/dev/mem", O_RDONLY | O_SYNC, 0);
	if (mem < 0)
		fail("cannot open ", "/dev/mem");
	map = sys6(NR_mmap2, 0, (long)len, PROT_READ, MAP_SHARED, mem, (long)(addr >> 12));
	if (map < 0 && map > -4096L)
		fail("mmap2 failed: ", argv[1]);
	copy_out(map, len, argv[1]);
	sys(NR_munmap, map, (long)len, 0);
	sys(NR_exit, 0, 0, 0);
}

/* The kernel enters with sp at argc, argv[]: hand it to C as is */
__attribute__((naked)) void _start(void)
{
	__asm__ volatile("mov r0, sp\n\tb memdump_main");
}
