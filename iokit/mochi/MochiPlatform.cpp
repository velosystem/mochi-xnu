#include "MochiPlatform.h"

#include <IOKit/IOLib.h>
#include <IOKit/IOBSD.h>
#include <IOKit/IOUserClient.h>

extern "C" {
#include <architecture/i386/pio.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
extern uint32_t acpi_copy_enabled_lapic_ids(uint32_t *ids, uint32_t max_ids);
extern uint32_t ml_get_cpuid(uint32_t lapic_index);
extern int mochi_virtio_blk_attach(int unit, dev_t *dev);
}

#define super IOPlatformExpert
OSDefineMetaClassAndStructors(MochiPlatformExpert, IOPlatformExpert);

bool
MochiPlatformExpert::start(IOService *provider)
{
	if (!super::start(provider)) {
		return false;
	}

	/*
	 * IOKitInitializeTime() waits for these two. The clock is read directly
	 * from CMOS, and there is no NVRAM.
	 */
	publishResource("IORTC", kOSBooleanTrue);
	publishResource("IONVRAM", kOSBooleanTrue);

	startProcessors();
	registerService();
	return true;
}

bool
MochiPlatformExpert::getMachineName(char *name, int maxLength)
{
	strlcpy(name, "x86_64", maxLength);
	return true;
}

bool
MochiPlatformExpert::getModelName(char *name, int maxLength)
{
	strlcpy(name, "MochiPC", maxLength);
	return true;
}

void
MochiPlatformExpert::startProcessors()
{
	enum { kMaxLapics = 64 };
	uint32_t ids[kMaxLapics];
	MochiCPU *cpus[kMaxLapics];
	uint32_t n = min(acpi_copy_enabled_lapic_ids(ids, kMaxLapics), kMaxLapics);

	if (n == 0) {
		panic("MochiPlatform: the ACPI MADT lists no processors");
	}

	/* The firmware lists the boot processor first. */
	for (uint32_t i = 0; i < n; i++) {
		cpus[i] = MochiCPU::create(this, ids[i], i == 0);
		if (!cpus[i]) {
			panic("MochiPlatform: cannot register processor %u", i);
		}
	}
	ml_set_max_cpus(n);

	/*
	 * Starting the first one sorts them and fixes their numbers. The others
	 * have to be started in the order of those numbers.
	 */
	cpus[0]->activate(true);
	for (uint32_t number = 1; number < n; number++) {
		for (uint32_t i = 1; i < n; i++) {
			if (ml_get_cpuid(cpus[i]->lapicID()) == number) {
				cpus[i]->activate(false);
				break;
			}
		}
	}
	IOLog("MochiPlatform: %u processor(s)\n", n);
}

int
MochiPlatformExpert::haltRestart(unsigned int type)
{
	switch (type) {
	case kPEHaltCPU:
	case kPEUPSDelayHaltCPU:
		/* ACPI S5 at the PM1a control port that QEMU uses. */
		outw(0x604, 0x2000);
		IOLog("MochiPlatform: it is now safe to turn off the machine\n");
		for (;;) {
			__asm__ volatile ("cli; hlt");
		}
	case kPERestartCPU:
	case kPEPanicRestartCPU:
		outb(0xcf9, 0x02);              /* reset control register */
		outb(0xcf9, 0x06);
		outb(0x64, 0xfe);               /* then the keyboard controller */
		return 0;
	default:
		return super::haltRestart(type);
	}
}

/* ---- CMOS real-time clock, kept in UTC ------------------------------------ */

static uint8_t
cmos(uint8_t reg)
{
	outb(0x70, reg);
	return inb(0x71);
}

void
MochiPlatformExpert::getUTCTimeOfDay(clock_sec_t *secs, clock_nsec_t *nsecs)
{
	uint8_t t[6], again[6];
	static const uint8_t regs[6] = { 0, 2, 4, 7, 8, 9 };

	/* Read until two passes agree, so as not to see it mid-update. */
	do {
		for (int i = 0; i < 1000000 && (cmos(0x0a) & 0x80); i++) {
		}
		for (int i = 0; i < 6; i++) {
			t[i] = cmos(regs[i]);
		}
		for (int i = 0; i < 6; i++) {
			again[i] = cmos(regs[i]);
		}
	} while (memcmp(t, again, sizeof(t)) != 0);

	uint8_t status = cmos(0x0b);
	bool pm = t[2] & 0x80;
	t[2] &= 0x7f;
	if (!(status & 0x04)) {                 /* BCD */
		for (int i = 0; i < 6; i++) {
			t[i] = (uint8_t)((t[i] >> 4) * 10 + (t[i] & 15));
		}
	}
	if (!(status & 0x02)) {                 /* 12-hour clock */
		t[2] = (uint8_t)(t[2] % 12 + (pm ? 12 : 0));
	}

	/* Days since 1970, counting years from March. */
	long y = 2000 + t[5], m = t[4];
	if (m <= 2) {
		y--;
		m += 12;
	}
	long days = 365 * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + t[3] - 1 - 719468;
	*secs = (clock_sec_t)(((days * 24 + t[2]) * 60 + t[1]) * 60 + t[0]);
	*nsecs = 0;
}

void
MochiPlatformExpert::setUTCTimeOfDay(clock_sec_t, clock_nsec_t)
{
	/* The hardware clock is left alone. */
}

bool
MochiPlatformExpert::getProductName(char *name, int maxLength)
{
	strlcpy(name, "Mochi-PC", maxLength);
	return true;
}

bool
MochiPlatformExpert::getTargetName(char *name, int maxLength)
{
	strlcpy(name, "Mochi-PC", maxLength);
	return true;
}

/* ---- Processors --------------------------------------------------------- */

#undef super
#define super IOCPU
OSDefineMetaClassAndStructors(MochiCPU, IOCPU);

MochiCPU *
MochiCPU::create(IOService *platform, UInt32 lapicID, bool boot)
{
	IOService *nub = new IOService;
	MochiCPU *cpu = new MochiCPU;

	if (!nub || !nub->init() || !cpu || !cpu->init()) {
		return NULL;
	}
	nub->setName("cpu");
	nub->attach(platform);
	cpu->_lapicID = lapicID;
	if (!cpu->attach(nub) || !cpu->start(nub)) {
		return NULL;
	}
	if (ml_processor_register((cpu_id_t)cpu, lapicID, &cpu->machProcessor, boot, FALSE) != KERN_SUCCESS) {
		return NULL;
	}
	cpu->setCPUState(kIOCPUStateUninitalized);
	return cpu;
}

kern_return_t
MochiCPU::activate(bool boot)
{
	kern_return_t kr = ml_processor_register((cpu_id_t)this, _lapicID, &machProcessor, boot, TRUE);
	setCPUNumber(ml_get_cpuid(_lapicID));
	registerService();
	return kr;
}

void
MochiCPU::initCPU(bool)
{
	setCPUState(kIOCPUStateRunning);
}

void
MochiCPU::quiesceCPU(void)
{
}

kern_return_t
MochiCPU::startCPU(vm_offset_t, vm_offset_t)
{
	return KERN_FAILURE;            /* XNU sends the startup IPIs itself */
}

void
MochiCPU::haltCPU(void)
{
}

const OSSymbol *
MochiCPU::getCPUName(void)
{
	char name[16];
	snprintf(name, sizeof(name), "CPU%u", (unsigned)getCPUNumber());
	return OSSymbol::withCString(name);
}

/* ---- virtio disks --------------------------------------------------------- */

#undef super
#define super IOService
OSDefineMetaClassAndStructors(MochiVirtioBlock, IOService);

/* Matched once, on the resource that says the BSD layer is ready. */
bool
MochiVirtioBlock::start(IOService *provider)
{
	dev_t dev;

	if (!super::start(provider)) {
		return false;
	}
	for (int unit = 0; mochi_virtio_blk_attach(unit, &dev) == 0; unit++) {
		char name[16];
		IOService *disk = new IOService;
		if (!disk || !disk->init()) {
			return false;
		}
		snprintf(name, sizeof(name), "disk%d", unit);
		disk->setName(name);
		disk->setProperty(kIOBSDNameKey, name);
		disk->setProperty(kIOBSDUnitKey, unit, 32);
		disk->setProperty(kIOBSDMajorKey, major(dev), 32);
		disk->setProperty(kIOBSDMinorKey, minor(dev), 32);
		disk->attach(this);
		disk->registerService();
	}
	return true;
}
