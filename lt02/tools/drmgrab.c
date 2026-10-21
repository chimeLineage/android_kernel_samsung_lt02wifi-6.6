// SPDX-License-Identifier: GPL-2.0-only
/*
 * drmgrab: writes the framebuffer a DRM card's first CRTC scans to stdout,
 * pitch times height bytes. For the SM-T210 on pxa988-lcd, whose frames are
 * GEM DMA buffers in RAM, which /dev/mem (STRICT_DEVMEM) does not map:
 * GETRESOURCES, GETCRTC for the CRTC's framebuffer, GETFB for its GEM handle
 * (root has CAP_SYS_ADMIN, which GETFB wants from a non-master), MAP_DUMB and
 * mmap. Prints "W H PITCH BPP" to stderr. lt02/tools/fb-png.py reads the
 * dump when it is 1024x600 with a 4096 byte pitch.
 *
 * usage: drmgrab /dev/dri/cardN > file    (exit 1 on any failure)
 *
 * No libc, raw ARM EABI system calls, like regread.c and memdump.c:
 * clang --target=armv7a-linux-gnueabihf -marm -O2 -ffreestanding
 *       -fno-stack-protector -nostdlib -static -fuse-ld=lld -o drmgrab drmgrab.c
 */

#define NR_exit		1
#define NR_write	4
#define NR_open		5
#define NR_ioctl	54
#define NR_munmap	91
#define NR_mmap2	192
#define O_RDWR		2
#define PROT_READ	1
#define MAP_SHARED	1

typedef unsigned int u32;
typedef unsigned long long u64;

/* include/uapi/drm/drm_mode.h */
struct drm_mode_card_res {
	u64 fb_id_ptr, crtc_id_ptr, connector_id_ptr, encoder_id_ptr;
	u32 count_fbs, count_crtcs, count_connectors, count_encoders;
	u32 min_width, max_width, min_height, max_height;
};

struct drm_mode_modeinfo {
	u32 clock;
	unsigned short hdisplay, hsync_start, hsync_end, htotal, hskew;
	unsigned short vdisplay, vsync_start, vsync_end, vtotal, vscan;
	u32 vrefresh, flags, type;
	char name[32];
};

struct drm_mode_crtc {
	u64 set_connectors_ptr;
	u32 count_connectors, crtc_id, fb_id, x, y, gamma_size, mode_valid;
	struct drm_mode_modeinfo mode;
};

struct drm_mode_fb_cmd {
	u32 fb_id, width, height, pitch, bpp, depth, handle;
};

struct drm_mode_map_dumb {
	u32 handle, pad;
	u64 offset;
};

/* _IOWR('d', nr, size) */
#define DRM_IOWR(nr, size)	(0xc0000000u | ((u32)(size) << 16) | ('d' << 8) | (nr))
#define DRM_IOCTL_MODE_GETRESOURCES	DRM_IOWR(0xa0, sizeof(struct drm_mode_card_res))
#define DRM_IOCTL_MODE_GETCRTC		DRM_IOWR(0xa1, sizeof(struct drm_mode_crtc))
#define DRM_IOCTL_MODE_GETFB		DRM_IOWR(0xad, sizeof(struct drm_mode_fb_cmd))
#define DRM_IOCTL_MODE_MAP_DUMB		DRM_IOWR(0xb3, sizeof(struct drm_mode_map_dumb))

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

static void fail(const char *what)
{
	err("drmgrab: ");
	err(what);
	err("\n");
	sys(NR_exit, 1, 0, 0);
}

static void err_num(u32 v)
{
	char buf[12];
	int i = 11;

	buf[i] = 0;
	do {
		buf[--i] = '0' + v % 10;
		v /= 10;
	} while (v);
	err(buf + i);
}

static void zero(void *p, unsigned int n)
{
	volatile char *c = p;

	while (n--)
		*c++ = 0;
}

static u32 buf[16384];	/* 64 KiB, see memdump.c */

void drmgrab_main(long *sp)
{
	long argc = sp[0];
	char **argv = (char **)(sp + 1);
	struct drm_mode_card_res res;
	struct drm_mode_crtc crtc;
	struct drm_mode_fb_cmd fb;
	struct drm_mode_map_dumb map;
	u32 crtcs[4], len, done, chunk, i;
	const volatile u32 *src;
	long fd, m, n, sent;

	if (argc != 2)
		fail("usage: drmgrab /dev/dri/cardN");
	fd = sys(NR_open, (long)argv[1], O_RDWR, 0);
	if (fd < 0)
		fail("cannot open the card");

	zero(&res, sizeof(res));
	if (sys(NR_ioctl, fd, DRM_IOCTL_MODE_GETRESOURCES, (long)&res) < 0 || !res.count_crtcs)
		fail("GETRESOURCES failed or no CRTC");
	if (res.count_crtcs > 4)
		res.count_crtcs = 4;
	res.count_fbs = res.count_connectors = res.count_encoders = 0;
	res.crtc_id_ptr = (unsigned long)crtcs;
	if (sys(NR_ioctl, fd, DRM_IOCTL_MODE_GETRESOURCES, (long)&res) < 0)
		fail("GETRESOURCES with the CRTC list failed");

	zero(&crtc, sizeof(crtc));
	crtc.crtc_id = crtcs[0];
	if (sys(NR_ioctl, fd, DRM_IOCTL_MODE_GETCRTC, (long)&crtc) < 0 || !crtc.fb_id)
		fail("GETCRTC failed or no framebuffer on it");

	zero(&fb, sizeof(fb));
	fb.fb_id = crtc.fb_id;
	if (sys(NR_ioctl, fd, DRM_IOCTL_MODE_GETFB, (long)&fb) < 0 || !fb.handle)
		fail("GETFB failed or gave no handle (root?)");

	zero(&map, sizeof(map));
	map.handle = fb.handle;
	if (sys(NR_ioctl, fd, DRM_IOCTL_MODE_MAP_DUMB, (long)&map) < 0)
		fail("MAP_DUMB failed");

	len = fb.pitch * fb.height;
	m = sys6(NR_mmap2, 0, (long)len, PROT_READ, MAP_SHARED, fd, (long)(map.offset >> 12));
	if (m < 0 && m > -4096L)
		fail("mmap2 failed");

	err_num(fb.width); err(" "); err_num(fb.height); err(" ");
	err_num(fb.pitch); err(" "); err_num(fb.bpp); err("\n");

	src = (const volatile u32 *)m;
	for (done = 0; done < len; done += chunk) {
		chunk = len - done < sizeof(buf) ? len - done : sizeof(buf);
		for (i = 0; i < chunk / 4; i++)
			buf[i] = src[done / 4 + i];
		for (sent = 0; sent < (long)chunk; sent += n) {
			n = sys(NR_write, 1, (long)buf + sent, (long)chunk - sent);
			if (n <= 0)
				fail("write to stdout failed");
		}
	}
	sys(NR_munmap, m, (long)len, 0);
	sys(NR_exit, 0, 0, 0);
}

/* The kernel enters with sp at argc, argv[]: hand it to C as is */
__attribute__((naked)) void _start(void)
{
	__asm__ volatile("mov r0, sp\n\tb drmgrab_main");
}
