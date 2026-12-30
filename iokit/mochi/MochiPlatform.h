#ifndef _MOCHI_PLATFORM_H_
#define _MOCHI_PLATFORM_H_

#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOCPU.h>

/*
 * Platform expert for a plain ACPI PC. It does the parts of
 * AppleACPIPlatform.kext that XNU cannot boot without: starts the processors,
 * reads the real-time clock, and restarts or powers off the machine.
 */
class MochiPlatformExpert : public IOPlatformExpert
{
	OSDeclareDefaultStructors(MochiPlatformExpert);

public:
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual bool getMachineName(char *name, int maxLength) APPLE_KEXT_OVERRIDE;
	virtual bool getModelName(char *name, int maxLength) APPLE_KEXT_OVERRIDE;
	int haltRestart(unsigned int type) APPLE_KEXT_OVERRIDE;
	void getUTCTimeOfDay(clock_sec_t *secs, clock_nsec_t *nsecs) APPLE_KEXT_OVERRIDE;
	void setUTCTimeOfDay(clock_sec_t secs, clock_nsec_t nsecs) APPLE_KEXT_OVERRIDE;
	bool getProductName(char *name, int maxLength) APPLE_KEXT_OVERRIDE;
	bool getTargetName(char *name, int maxLength) APPLE_KEXT_OVERRIDE;

private:
	void startProcessors();
};

class MochiCPU : public IOCPU
{
	OSDeclareDefaultStructors(MochiCPU);

public:
	static MochiCPU *create(IOService *platform, UInt32 lapicID, bool boot);
	kern_return_t activate(bool boot);
	UInt32 lapicID() const { return _lapicID; }

	void initCPU(bool boot) APPLE_KEXT_OVERRIDE;
	void quiesceCPU(void) APPLE_KEXT_OVERRIDE;
	kern_return_t startCPU(vm_offset_t start_paddr, vm_offset_t arg_paddr) APPLE_KEXT_OVERRIDE;
	void haltCPU(void) APPLE_KEXT_OVERRIDE;
	const OSSymbol *getCPUName(void) APPLE_KEXT_OVERRIDE;

private:
	UInt32 _lapicID;
};

/* An IOKit nub for a virtio disk, so that `rd=disk0` finds it. */
class MochiVirtioBlock : public IOService
{
	OSDeclareDefaultStructors(MochiVirtioBlock);

public:
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
};

#endif
