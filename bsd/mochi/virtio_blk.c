/*
 * Mochi: virtio block driver.
 *
 * Uses the legacy (0.9.5) PCI interface through port I/O, which transitional
 * devices such as QEMU's virtio-blk-pci also offer. Each disk has one worker
 * thread that runs one request at a time and polls for completion, so no
 * interrupt routing is needed. Data goes through a contiguous bounce buffer.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/buf.h>
#include <sys/conf.h>
#include <sys/disk.h>
#include <sys/fcntl.h>
#include <sys/kernel.h>
#include <sys/proc.h>
#include <sys/queue.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/uio_internal.h>
#include <sys/buf_internal.h>
#include <kern/thread.h>
#include <kern/locks.h>
#include <libkern/OSAtomic.h>
#include <miscfs/devfs/devfs.h>
#include <architecture/i386/pio.h>
#include <IOKit/IOLib.h>

#define VB_MAX_UNITS    8
#define VB_SECTOR       512
#define VB_BOUNCE       (1024 * 1024)

/* Legacy virtio PCI registers */
#define VR_HOST_FEATURES  0
#define VR_GUEST_FEATURES 4
#define VR_QUEUE_PFN      8
#define VR_QUEUE_SIZE     12
#define VR_QUEUE_SEL      14
#define VR_QUEUE_NOTIFY   16
#define VR_STATUS         18
#define VR_CONFIG         20

#define VS_ACK       1
#define VS_DRIVER    2
#define VS_DRIVER_OK 4
#define VS_FAILED    128

#define VBF_RO       (1u << 5)
#define VBF_FLUSH    (1u << 9)

#define VBT_IN       0
#define VBT_OUT      1
#define VBT_FLUSH    4

struct vq_desc { uint64_t addr; uint32_t len; uint16_t flags, next; };
#define VQD_NEXT  1
#define VQD_WRITE 2
struct vq_avail { uint16_t flags, idx, ring[]; };
struct vq_used { uint16_t flags; volatile uint16_t idx; struct { uint32_t id, len; } ring[]; };

struct vb_req {
	uint32_t type, prio;
	uint64_t sector;
	volatile uint8_t status;
};

struct vb_softc {
	uint16_t        io;
	uint16_t        qsize;
	uint16_t        last_used;
	bool            readonly;
	bool            can_flush;
	uint64_t        sectors;
	struct vq_desc  *desc;
	struct vq_avail *avail;
	struct vq_used  *used;
	struct vb_req   *req;
	uint64_t        req_pa;
	uint8_t         *bounce;
	uint64_t        bounce_pa;
	lck_mtx_t       lock;                   /* protects queue */
	lck_mtx_t       hw_lock;                /* one request at a time */
	TAILQ_HEAD(, buf) queue;
};

static LCK_GRP_DECLARE(vb_grp, "mochi_virtio_blk");
static struct vb_softc *vb_units[VB_MAX_UNITS];
static int vb_bmajor = -1, vb_cmajor = -1;

/* ---- PCI ----------------------------------------------------------------- */

static uint32_t
pci_read(int bus, int dev, int fn, int reg)
{
	outl(0xcf8, 0x80000000u | (uint32_t)(bus << 16 | dev << 11 | fn << 8 | (reg & 0xfc)));
	return inl(0xcfc);
}

static void
pci_write(int bus, int dev, int fn, int reg, uint32_t v)
{
	outl(0xcf8, 0x80000000u | (uint32_t)(bus << 16 | dev << 11 | fn << 8 | (reg & 0xfc)));
	outl(0xcfc, v);
}

/* Finds the nth legacy or transitional virtio disk. Returns its I/O base. */
static uint16_t
vb_find(int nth)
{
	for (int bus = 0; bus < 256; bus++) {
		for (int dev = 0; dev < 32; dev++) {
			for (int fn = 0; fn < 8; fn++) {
				uint32_t id = pci_read(bus, dev, fn, 0);
				if ((id & 0xffff) == 0xffff) {
					if (fn == 0) {
						break;
					}
					continue;
				}
				uint32_t bar0 = pci_read(bus, dev, fn, 0x10);
				if (id == 0x10011af4 && (bar0 & 1) && nth-- == 0) {
					/* I/O space and bus mastering on, INTx off */
					uint32_t cmd = pci_read(bus, dev, fn, 4) & 0xffff;
					pci_write(bus, dev, fn, 4, cmd | 0x405);
					return (uint16_t)(bar0 & ~3u);
				}
				if (fn == 0 && !(pci_read(bus, dev, 0, 0x0c) & 0x00800000)) {
					break;          /* single function */
				}
			}
		}
	}
	return 0;
}

/* ---- Requests -------------------------------------------------------------- */

/* Runs one request of up to VB_BOUNCE bytes. Called with hw_lock held. */
static int
vb_exec(struct vb_softc *sc, uint32_t type, uint64_t sector, uint32_t len)
{
	uint16_t n = 0;

	sc->req->type = type;
	sc->req->prio = 0;
	sc->req->sector = sector;
	sc->req->status = 0xff;

	sc->desc[n++] = (struct vq_desc){ .addr = sc->req_pa, .len = 16, .flags = VQD_NEXT, .next = 1 };
	if (len) {
		sc->desc[n] = (struct vq_desc){
			.addr = sc->bounce_pa, .len = len,
			.flags = VQD_NEXT | (type == VBT_IN ? VQD_WRITE : 0), .next = (uint16_t)(n + 1)
		};
		n++;
	}
	sc->desc[n] = (struct vq_desc){
		.addr = sc->req_pa + offsetof(struct vb_req, status), .len = 1, .flags = VQD_WRITE
	};

	sc->avail->ring[sc->avail->idx % sc->qsize] = 0;
	OSMemoryBarrier();
	sc->avail->idx++;
	OSMemoryBarrier();
	outw(sc->io + VR_QUEUE_NOTIFY, 0);

	/* Spin for the usual quick answer, then back off. */
	for (uint32_t i = 0; sc->used->idx == sc->last_used; i++) {
		if (i < 20000) {
			__asm__ volatile ("pause");
		} else {
			IOSleep(1);
		}
	}
	OSMemoryBarrier();
	sc->last_used++;
	return sc->req->status == 0 ? 0 : EIO;
}

static int
vb_flush(struct vb_softc *sc)
{
	int error = 0;
	if (sc->can_flush) {
		lck_mtx_lock(&sc->hw_lock);
		error = vb_exec(sc, VBT_FLUSH, 0, 0);
		lck_mtx_unlock(&sc->hw_lock);
	}
	return error;
}

static void
vb_do_buf(struct vb_softc *sc, buf_t bp)
{
	const bool reading = buf_flags(bp) & B_READ;
	const uint32_t count = buf_count(bp);
	uint64_t sector = (uint64_t)buf_blkno(bp);
	uint32_t done = 0;
	caddr_t va = NULL;
	int error = 0;

	if ((count % VB_SECTOR) != 0 || sector > sc->sectors ||
	    count / VB_SECTOR > sc->sectors - sector) {
		/* Reading at the very end is EOF, anything else is an error. */
		error = (reading && sector == sc->sectors) ? 0 : EINVAL;
	} else if (!reading && sc->readonly) {
		error = EROFS;
	} else if (count > 0) {
		error = buf_map(bp, &va);
		while (error == 0 && done < count) {
			uint32_t n = MIN(count - done, VB_BOUNCE);
			lck_mtx_lock(&sc->hw_lock);
			if (!reading) {
				memcpy(sc->bounce, va + done, n);
			}
			error = vb_exec(sc, reading ? VBT_IN : VBT_OUT, sector + done / VB_SECTOR, n);
			if (error == 0 && reading) {
				memcpy(va + done, sc->bounce, n);
			}
			lck_mtx_unlock(&sc->hw_lock);
			if (error == 0) {
				done += n;
			}
		}
		if (va) {
			buf_unmap(bp);
		}
		if (error == 0 && !reading && (buf_flags(bp) & B_FUA)) {
			error = vb_flush(sc);
		}
	}
	if (error) {
		buf_seterror(bp, error);
	}
	buf_setresid(bp, count - done);
	buf_biodone(bp);
}

static void
vb_worker(void *arg, __unused wait_result_t wr)
{
	struct vb_softc *sc = arg;

	for (;;) {
		buf_t bp;
		lck_mtx_lock(&sc->lock);
		while ((bp = TAILQ_FIRST(&sc->queue)) == NULL) {
			msleep(&sc->queue, &sc->lock, PRIBIO, "vblkidle", NULL);
		}
		TAILQ_REMOVE(&sc->queue, bp, b_act);
		lck_mtx_unlock(&sc->lock);
		vb_do_buf(sc, bp);
	}
}

/* ---- Device switch --------------------------------------------------------- */

static struct vb_softc *
vb_sc(dev_t dev)
{
	return minor(dev) < VB_MAX_UNITS ? vb_units[minor(dev)] : NULL;
}

static int
vb_open(dev_t dev, int flags, __unused int devtype, __unused struct proc *p)
{
	struct vb_softc *sc = vb_sc(dev);
	if (!sc) {
		return ENXIO;
	}
	return ((flags & FWRITE) && sc->readonly) ? EACCES : 0;
}

static int
vb_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused struct proc *p)
{
	return 0;
}

static void
vb_strategy(buf_t bp)
{
	struct vb_softc *sc = vb_sc(buf_device(bp));

	if (!sc) {
		buf_seterror(bp, ENXIO);
		buf_biodone(bp);
		return;
	}
	lck_mtx_lock(&sc->lock);
	TAILQ_INSERT_TAIL(&sc->queue, bp, b_act);
	lck_mtx_unlock(&sc->lock);
	wakeup(&sc->queue);
}

static int
vb_ioctl(dev_t dev, u_long cmd, caddr_t data, __unused int flag, __unused struct proc *p)
{
	struct vb_softc *sc = vb_sc(dev);

	if (!sc) {
		return ENXIO;
	}
	switch (cmd) {
	case DKIOCGETBLOCKSIZE:
	case DKIOCGETPHYSICALBLOCKSIZE:
		*(uint32_t *)data = VB_SECTOR;
		return 0;
	case DKIOCSETBLOCKSIZE:
		return *(uint32_t *)data == VB_SECTOR ? 0 : EINVAL;
	case DKIOCGETBLOCKCOUNT:
		*(uint64_t *)data = sc->sectors;
		return 0;
	case DKIOCGETMAXBLOCKCOUNTREAD:
	case DKIOCGETMAXBLOCKCOUNTWRITE:
		*(uint64_t *)data = VB_BOUNCE / VB_SECTOR;
		return 0;
	case DKIOCGETMAXBYTECOUNTREAD:
	case DKIOCGETMAXBYTECOUNTWRITE:
		*(uint64_t *)data = VB_BOUNCE;
		return 0;
	case DKIOCISWRITABLE:
		*(uint32_t *)data = !sc->readonly;
		return 0;
	case DKIOCISFORMATTED:
	case DKIOCISVIRTUAL:
		*(uint32_t *)data = 1;
		return 0;
	case DKIOCGETFEATURES:
		*(uint32_t *)data = 0;
		return 0;
	case DKIOCSYNCHRONIZECACHE:
	case DKIOCSYNCHRONIZE:
		return vb_flush(sc);
	default:
		return ENOTTY;
	}
}

static int
vb_psize(__unused dev_t dev)
{
	return VB_SECTOR;
}

static int
vb_rw(dev_t dev, struct uio *uio, __unused int ioflag)
{
	return physio(vb_strategy, NULL, dev,
	           uio_rw(uio) == UIO_READ ? B_READ : B_WRITE, minphys, uio, VB_SECTOR);
}

static const struct bdevsw vb_bdevsw = {
	.d_open = vb_open,
	.d_close = vb_close,
	.d_strategy = vb_strategy,
	.d_ioctl = vb_ioctl,
	.d_dump = eno_dump,
	.d_psize = vb_psize,
	.d_type = D_DISK,
};
static const struct cdevsw vb_cdevsw = {
	.d_open = vb_open,
	.d_close = vb_close,
	.d_read = vb_rw,
	.d_write = vb_rw,
	.d_ioctl = vb_ioctl,
	.d_stop = eno_stop,
	.d_reset = eno_reset,
	.d_select = eno_select,
	.d_mmap = eno_mmap,
	.d_strategy = eno_strat,
	.d_type = D_DISK,
};

/* ---- Attach ------------------------------------------------------------------ */

/* Attaches the unit'th virtio disk as /dev/disk<unit> and /dev/rdisk<unit>. */
int
mochi_virtio_blk_attach(int unit, dev_t *dev)
{
	IOPhysicalAddress pa;
	thread_t thread;
	uint16_t io;

	if (unit >= VB_MAX_UNITS || (io = vb_find(unit)) == 0) {
		return ENXIO;
	}

	struct vb_softc *sc = IOMalloc(sizeof(*sc));
	bzero(sc, sizeof(*sc));
	sc->io = io;
	lck_mtx_init(&sc->lock, &vb_grp, LCK_ATTR_NULL);
	lck_mtx_init(&sc->hw_lock, &vb_grp, LCK_ATTR_NULL);
	TAILQ_INIT(&sc->queue);

	outb(io + VR_STATUS, 0);
	outb(io + VR_STATUS, VS_ACK);
	outb(io + VR_STATUS, VS_ACK | VS_DRIVER);
	uint32_t features = inl(io + VR_HOST_FEATURES);
	sc->readonly = features & VBF_RO;
	sc->can_flush = features & VBF_FLUSH;
	outl(io + VR_GUEST_FEATURES, features & (VBF_RO | VBF_FLUSH));

	outw(io + VR_QUEUE_SEL, 0);
	sc->qsize = inw(io + VR_QUEUE_SIZE);
	size_t avail_end = sc->qsize * sizeof(struct vq_desc) + 6 + 2 * sc->qsize;
	size_t used_off = round_page(avail_end);
	size_t ring_size = used_off + round_page(6 + 8 * sc->qsize);
	uint8_t *ring = sc->qsize ? IOMallocContiguous(ring_size, PAGE_SIZE, &pa) : NULL;
	if (ring == NULL) {
		goto fail;
	}
	bzero(ring, ring_size);
	sc->desc = (struct vq_desc *)ring;
	sc->avail = (struct vq_avail *)(ring + sc->qsize * sizeof(struct vq_desc));
	sc->avail->flags = 1;                   /* no interrupts, please */
	sc->used = (struct vq_used *)(ring + used_off);
	outl(io + VR_QUEUE_PFN, (uint32_t)(pa >> 12));

	sc->req = IOMallocContiguous(sizeof(*sc->req), 64, &pa);
	sc->req_pa = pa;
	sc->bounce = IOMallocContiguous(VB_BOUNCE, PAGE_SIZE, &pa);
	sc->bounce_pa = pa;
	if (sc->req == NULL || sc->bounce == NULL) {
		goto fail;
	}
	sc->sectors = inl(io + VR_CONFIG) | (uint64_t)inl(io + VR_CONFIG + 4) << 32;
	outb(io + VR_STATUS, VS_ACK | VS_DRIVER | VS_DRIVER_OK);

	if (vb_bmajor < 0) {
		vb_bmajor = bdevsw_add(-1, &vb_bdevsw);
		vb_cmajor = cdevsw_add_with_bdev(-1, &vb_cdevsw, vb_bmajor);
	}
	if (vb_bmajor < 0 || vb_cmajor < 0) {
		goto fail;
	}
	vb_units[unit] = sc;
	if (kernel_thread_start(vb_worker, sc, &thread) != KERN_SUCCESS) {
		vb_units[unit] = NULL;
		goto fail;
	}
	thread_deallocate(thread);

	*dev = makedev(vb_bmajor, unit);
	devfs_make_node(*dev, DEVFS_BLOCK, UID_ROOT, GID_OPERATOR, 0640, "disk%d", unit);
	devfs_make_node(makedev(vb_cmajor, unit), DEVFS_CHAR, UID_ROOT, GID_OPERATOR, 0640, "rdisk%d", unit);
	printf("disk%d: virtio block, %llu MB%s\n", unit, sc->sectors / 2048,
	    sc->readonly ? ", read-only" : "");
	return 0;

fail:
	/* Resetting the device first makes it let go of the memory. */
	outb(io + VR_STATUS, 0);
	outb(io + VR_STATUS, VS_FAILED);
	printf("disk%d: virtio block device failed to start\n", unit);
	return EIO;
}
