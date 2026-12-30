/*
 * Mochi boot loader: loads an x86_64 XNU Mach-O kernel and starts it.
 *
 * It is a Multiboot v1 image, so `qemu -kernel` and GRUB can both start it.
 * The kernel is the first Multiboot module. The loader copies its segments to
 * their physical addresses, and builds what Apple's EFI booter would provide:
 * boot_args, an EFI-style memory map, a flattened device tree and an EFI
 * system table that points to the ACPI RSDP.
 */
#include <stdint.h>
#include <stddef.h>

/* ---- Multiboot --------------------------------------------------------- */

#define MB_BOOT_MAGIC   0x2BADB002u
#define MB_INFO_CMDLINE (1u << 2)
#define MB_INFO_MODS    (1u << 3)
#define MB_INFO_MMAP    (1u << 6)

struct mb_info {
	uint32_t flags, mem_lower, mem_upper, boot_device, cmdline;
	uint32_t mods_count, mods_addr, syms[4], mmap_length, mmap_addr;
};
struct mb_mod { uint32_t start, end, string, pad; };
struct mb_mmap { uint32_t size; uint64_t addr, len; uint32_t type; } __attribute__((packed));

/* ---- Mach-O ------------------------------------------------------------ */

#define MH_MAGIC_64    0xfeedfacfu
#define LC_SEGMENT_64  0x19
#define LC_UNIXTHREAD  0x5

struct mach_header_64 {
	uint32_t magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved;
};
struct load_command { uint32_t cmd, cmdsize; };
struct segment_command_64 {
	uint32_t cmd, cmdsize;
	char     segname[16];
	uint64_t vmaddr, vmsize, fileoff, filesize;
	uint32_t maxprot, initprot, nsects, flags;
};
struct unixthread_64 {
	uint32_t cmd, cmdsize, flavor, count;
	uint64_t regs[21];      /* x86_thread_state64_t: rip is register 16 */
};

/* ---- XNU boot_args, see pexpert/pexpert/i386/boot.h ---------------------- */

struct boot_args {
	uint16_t Revision, Version;
	uint8_t  efiMode, debugMode;
	uint16_t flags;
	char     CommandLine[1024];
	uint32_t MemoryMap, MemoryMapSize, MemoryMapDescriptorSize, MemoryMapDescriptorVersion;
	uint32_t VideoV1[6];
	uint32_t deviceTreeP, deviceTreeLength;
	uint32_t kaddr, ksize;
	uint32_t efiRuntimeServicesPageStart, efiRuntimeServicesPageCount;
	uint64_t efiRuntimeServicesVirtualPageStart;
	uint32_t efiSystemTable, kslide;
	uint32_t performanceDataStart, performanceDataSize;
	uint32_t keyStoreDataStart, keyStoreDataSize;
	uint64_t bootMemStart, bootMemSize, PhysicalMemorySize, FSBFrequency;
	uint64_t pciConfigSpaceBaseAddress;
	uint32_t pciConfigSpaceStartBusNumber, pciConfigSpaceEndBusNumber;
	uint32_t csrActiveConfig, csrCapabilities, boot_SMC_plimit;
	uint16_t bootProgressMeterStart, bootProgressMeterEnd;
	uint8_t  rest[4096 - 1192];
} __attribute__((packed));
_Static_assert(offsetof(struct boot_args, rest) == 1192, "boot_args layout");
_Static_assert(sizeof(struct boot_args) == 4096, "boot_args size");

#define kBootArgsFlagCSRActiveConfig (1 << 3)
#define CSR_ALLOW_EVERYTHING         0x67

struct efi_range {
	uint32_t type, pad;
	uint64_t phys, virt, pages, attr;
};
enum { kEfiReserved = 0, kEfiConventional = 7, kEfiUnusable = 8, kEfiACPIReclaim = 9, kEfiACPINVS = 10 };

struct efi_table_header { uint64_t sig; uint32_t rev, size, crc, resv; };
struct efi_config_table { uint32_t guid[4]; uint64_t table; };
struct efi_system_table {
	struct efi_table_header hdr;
	uint64_t vendor;
	uint32_t firmware_rev, pad;
	uint64_t con[6], runtime, boot;
	uint64_t nconfig, config;
};

/* ---- Small helpers ------------------------------------------------------ */

static inline void outb(uint16_t p, uint8_t v) { __asm__ volatile ("outb %0,%1" :: "a"(v), "Nd"(p)); }
static inline uint8_t inb(uint16_t p) { uint8_t v; __asm__ volatile ("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline uint64_t rdtsc(void) { uint64_t v; __asm__ volatile ("rdtsc" : "=A"(v)); return v; }

void *memcpy(void *d, const void *s, size_t n)
{
	void *r = d;
	__asm__ volatile ("rep movsb" : "+D"(d), "+S"(s), "+c"(n) :: "memory");
	return r;
}
void *memset(void *d, int c, size_t n)
{
	void *r = d;
	__asm__ volatile ("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
	return r;
}
static size_t slen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }

static void putch(char c)
{
	if (c == '\n') putch('\r');
	for (int i = 0; i < 100000 && !(inb(0x3f8 + 5) & 0x20); i++) { }
	outb(0x3f8, c);
}
static void puts_(const char *s) { while (*s) putch(*s++); }
static void puthex(uint32_t v)
{
	puts_("0x");
	for (int i = 28; i >= 0; i -= 4) putch("0123456789abcdef"[(v >> i) & 15]);
}
static void putdec(uint32_t v)
{
	char b[11]; int i = 10; b[10] = 0;
	do { b[--i] = '0' + v % 10; v /= 10; } while (v);
	puts_(b + i);
}
static void die(const char *m)
{
	puts_("mochi-boot: error: "); puts_(m); puts_("\n");
	for (;;) __asm__ volatile ("cli; hlt");
}

static uint32_t crc32(const void *p, size_t n)
{
	const uint8_t *b = p; uint32_t c = ~0u;
	while (n--) {
		c ^= *b++;
		for (int i = 0; i < 8; i++) c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
	}
	return ~c;
}

/* Bump allocator, starting on the page after the kernel image. */
static uint32_t heap;
static void *alloc(size_t n, uint32_t align)
{
	heap = (heap + align - 1) & ~(align - 1);
	void *p = (void *)heap;
	memset(p, 0, n);
	heap += n;
	return p;
}

/* ---- Clocks ------------------------------------------------------------- */

#define LAPIC(r) (*(volatile uint32_t *)(0xfee00000u + (r)))

/* Times the TSC and the local APIC timer against 50 ms of PIT channel 2. */
static void calibrate(uint64_t *tsc_hz, uint64_t *apic_hz)
{
	const uint32_t pit = 1193182 / 20;
	LAPIC(0xf0) = 0x1ff;                    /* software enable */
	LAPIC(0x3e0) = 0xb;                     /* divide by 1 */
	LAPIC(0x320) = 0x10000;                 /* masked, one shot */
	outb(0x61, (inb(0x61) & ~2) | 1);
	outb(0x43, 0xb0);
	outb(0x42, pit & 0xff);
	outb(0x42, pit >> 8);
	LAPIC(0x380) = 0xffffffffu;
	uint64_t t0 = rdtsc();
	while (!(inb(0x61) & 0x20)) { }
	uint64_t t1 = rdtsc();
	uint32_t a = 0xffffffffu - LAPIC(0x390);
	LAPIC(0x380) = 0;
	*tsc_hz = (t1 - t0) * 20;
	*apic_hz = (uint64_t)a * 20;
}

/* ---- Flattened device tree, see pexpert/pexpert/device_tree.h ------------ */

static uint8_t *dt;
static void dt_u32(uint32_t v) { *(uint32_t *)dt = v; dt += 4; }
static void dt_node(uint32_t nprops, uint32_t nchildren) { dt_u32(nprops); dt_u32(nchildren); }
static void dt_prop(const char *name, const void *val, uint32_t len)
{
	memset(dt, 0, 32);
	memcpy(dt, name, slen(name));
	dt += 32;
	dt_u32(len);
	memset(dt, 0, (len + 3) & ~3u);
	memcpy(dt, val, len);
	dt += (len + 3) & ~3u;
}
static void dt_str(const char *name, const char *s) { dt_prop(name, s, slen(s) + 1); }

static int cpu_has_rdrand(void)
{
	uint32_t a = 1, b, c, d;
	__asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
	return (c >> 30) & 1;
}

/* RDRAND when there is one. Otherwise only timing jitter, which is weak. */
static void random_seed(uint8_t *out, int n)
{
	int hw = cpu_has_rdrand();
	uint64_t x = rdtsc();
	for (int i = 0; i < n; i++) {
		uint32_t r = 0;
		if (hw) __asm__ volatile ("1: rdrand %0; jnc 1b" : "=r"(r));
		for (int j = 0; j < 16; j++) {
			(void)inb(0x40);
			x ^= rdtsc(); x *= 0x100000001b3ull; x ^= x >> 29;
		}
		out[i] = (uint8_t)(x >> 13) ^ r;
	}
}

static uint32_t find_rsdp(void)
{
	volatile uint16_t *bda = (volatile uint16_t *)0x40e;
	__asm__ ("" : "+r"(bda));               /* hide the low address from gcc */
	uint32_t ebda = (uint32_t)*bda << 4;
	uint32_t from[2] = { ebda, 0xe0000 }, to[2] = { ebda + 1024, 0x100000 };
	for (int r = 0; r < 2; r++) {
		if (from[r] < 0x400) continue;
		for (uint32_t p = from[r] & ~15u; p < to[r]; p += 16) {
			const char *c = (const char *)p, *s = "RSD PTR ";
			int i; uint8_t sum = 0;
			for (i = 0; i < 8 && c[i] == s[i]; i++) { }
			if (i < 8) continue;
			for (i = 0; i < 20; i++) sum += c[i];
			if (sum == 0) return p;
		}
	}
	return 0;
}

/* ---- Main --------------------------------------------------------------- */

void enter_kernel(uint32_t entry, uint32_t boot_args) __attribute__((noreturn));
static uint32_t lo30(uint64_t va) { return (uint32_t)va & 0x3fffffffu; }

void loader_main(uint32_t magic, struct mb_info *mb)
{
	outb(0x3f8 + 1, 0); outb(0x3f8 + 3, 0x80); outb(0x3f8, 1); outb(0x3f8 + 1, 0);
	outb(0x3f8 + 3, 3); outb(0x3f8 + 2, 7); outb(0x3f8 + 4, 3);
	puts_("\nmochi-boot: XNU loader\n");

	if (magic != MB_BOOT_MAGIC) die("not started by a Multiboot loader");
	if (!(mb->flags & MB_INFO_MODS) || mb->mods_count < 1) die("no kernel module");
	if (!(mb->flags & MB_INFO_MMAP)) die("no memory map");

	/* 1. Kernel segments. */
	struct mb_mod *mod = (struct mb_mod *)mb->mods_addr;
	const uint8_t *img = (const uint8_t *)mod->start;
	const struct mach_header_64 *mh = (const void *)img;
	if (mh->magic != MH_MAGIC_64) die("module 0 is not a 64-bit Mach-O");

	uint32_t kstart = ~0u, kend = 0, entry = 0;
	const uint8_t *lc = img + sizeof(*mh);
	for (uint32_t i = 0; i < mh->ncmds; i++, lc += ((const struct load_command *)lc)->cmdsize) {
		const struct load_command *c = (const void *)lc;
		if (c->cmd == LC_SEGMENT_64) {
			const struct segment_command_64 *s = (const void *)lc;
			uint32_t pa = lo30(s->vmaddr);
			if (s->vmsize == 0) continue;
			if (pa < 0x100000 || pa + s->vmsize > 0x08000000) die("segment outside 1 MB..128 MB");
			if (s->filesize > s->vmsize ||
			    s->fileoff + s->filesize > mod->end - mod->start) die("truncated kernel");
			memset((void *)pa, 0, (uint32_t)s->vmsize);
			memcpy((void *)pa, img + (uint32_t)s->fileoff, (uint32_t)s->filesize);
			if (pa < kstart) kstart = pa;
			if (pa + (uint32_t)s->vmsize > kend) kend = pa + (uint32_t)s->vmsize;
		} else if (c->cmd == LC_UNIXTHREAD) {
			entry = lo30(((const struct unixthread_64 *)lc)->regs[16]);
		}
	}
	if (!entry) die("kernel has no entry point");
	puts_("mochi-boot: kernel "); puthex(kstart); puts_("-"); puthex(kend);
	puts_(" entry "); puthex(entry); puts_("\n");

	/* 2. boot_args and the tables, straight after the kernel. */
	heap = (kend + 4095) & ~4095u;
	struct boot_args *ba = alloc(sizeof(*ba), 4096);
	ba->Version = 2;
	ba->Revision = 0;
	ba->efiMode = 64;
	ba->flags = kBootArgsFlagCSRActiveConfig;
	ba->csrActiveConfig = CSR_ALLOW_EVERYTHING;
	ba->csrCapabilities = CSR_ALLOW_EVERYTHING;

	if (mb->flags & MB_INFO_CMDLINE) {
		const char *s = (const char *)mb->cmdline;
		while (*s && *s != ' ') s++;    /* skip the loader's own name */
		while (*s == ' ') s++;
		for (int i = 0; i < 1023 && s[i]; i++) ba->CommandLine[i] = s[i];
	}

	/* 3. Memory map. */
	struct efi_range *mm = alloc(64 * sizeof(*mm), 16);
	int n = 0;
	uint64_t total = 0;
	for (uint32_t p = mb->mmap_addr; p < mb->mmap_addr + mb->mmap_length && n < 64;) {
		struct mb_mmap *e = (void *)p;
		uint64_t a = e->addr, z = e->addr + e->len;
		if (e->type == 1) { a = (a + 4095) & ~4095ull; z &= ~4095ull; }
		else { a &= ~4095ull; z = (z + 4095) & ~4095ull; }
		if (z > a) {
			mm[n].type = e->type == 1 ? kEfiConventional : e->type == 3 ? kEfiACPIReclaim :
			    e->type == 4 ? kEfiACPINVS : e->type == 5 ? kEfiUnusable : kEfiReserved;
			mm[n].phys = a;
			mm[n].pages = (z - a) >> 12;
			mm[n].attr = 0xf;
			if (e->type == 1 || e->type == 3) total += z - a;
			n++;
		}
		p += e->size + 4;
	}
	ba->MemoryMap = (uint32_t)mm;
	ba->MemoryMapSize = n * sizeof(*mm);
	ba->MemoryMapDescriptorSize = sizeof(*mm);
	ba->MemoryMapDescriptorVersion = 1;
	/* Firmware keeps a little for itself; report the installed size. */
	ba->PhysicalMemorySize = (total + (16ull << 20) - 1) & ~((16ull << 20) - 1);

	/* 4. EFI system table: only there to lead the kernel to ACPI. */
	uint32_t rsdp = find_rsdp();
	if (!rsdp) die("no ACPI RSDP");
	if (((const uint8_t *)rsdp)[15] == 0) {
		/*
		 * An ACPI 1.0 RSDP is 20 bytes, but XNU checksums the 36 bytes
		 * of the 2.0 layout. Give it a zero-padded copy.
		 */
		void *copy = alloc(36, 16);
		memcpy(copy, (const void *)rsdp, 20);
		rsdp = (uint32_t)copy;
	}
	struct efi_config_table *cfg = alloc(sizeof(*cfg), 16);
	cfg->guid[0] = 0xeb9d2d30; cfg->guid[1] = 0x11d32d88;   /* ACPI 1.0 table GUID */
	cfg->guid[2] = 0x9000169au; cfg->guid[3] = 0x4dc13f27u;
	cfg->table = rsdp;
	struct efi_system_table *st = alloc(sizeof(*st), 16);
	st->hdr.sig = 0x5453595320494249ull;
	st->hdr.rev = 0x20000;
	st->hdr.size = sizeof(*st);
	st->nconfig = 1;
	st->config = (uint32_t)cfg;
	st->hdr.crc = crc32(st, sizeof(*st));
	ba->efiSystemTable = (uint32_t)st;

	/* 5. Clocks and the device tree. */
	uint64_t tsc_hz, bus_hz;
	calibrate(&tsc_hz, &bus_hz);
	puts_("mochi-boot: TSC "); putdec((uint32_t)(tsc_hz >> 10) / 977);
	puts_(" MHz, APIC timer "); putdec((uint32_t)(bus_hz >> 10) / 977);
	puts_(" MHz, RAM "); putdec((uint32_t)(ba->PhysicalMemorySize >> 20)); puts_(" MB\n");
	ba->FSBFrequency = bus_hz;

	uint8_t seed[64];
	random_seed(seed, sizeof(seed));
	uint64_t boot_tsc = rdtsc();
	uint32_t zero = 0;

	uint8_t *dt0 = alloc(8192, 4096);
	dt = dt0;
	dt_node(4, 2);
	dt_str("name", "/");
	dt_str("device_type", "root");
	dt_str("compatible", "Mochi-PC");
	dt_str("model", "Mochi-PC");
	  dt_node(2, 1);
	  dt_str("name", "chosen");
	  dt_prop("random-seed", seed, sizeof(seed));
	    dt_node(2, 0);
	    dt_str("name", "memory-map");
	    dt_prop("reserved", &zero, 4);
	  dt_node(1, 1);
	  dt_str("name", "efi");
	    dt_node(5, 0);
	    dt_str("name", "platform");
	    dt_prop("InitialTSC", &boot_tsc, 8);
	    dt_prop("FSBFrequency", &bus_hz, 8);
	    dt_prop("TSCFrequency", &tsc_hz, 8);
	    dt_prop("BusFrequency", &bus_hz, 8);
	ba->deviceTreeP = (uint32_t)dt0;
	ba->deviceTreeLength = dt - dt0;

	/* 6. The kernel treats kaddr..kaddr+ksize as in use. */
	heap = (heap + 4095) & ~4095u;
	ba->kaddr = kstart;
	ba->ksize = heap - kstart;
	if (heap >= 0x08000000) die("kernel too big");

	/* Mask the legacy PICs. XNU uses the APICs. */
	outb(0x21, 0xff); outb(0xa1, 0xff);
	puts_("mochi-boot: starting kernel\n");
	enter_kernel(entry, (uint32_t)ba);
}
