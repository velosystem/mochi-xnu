/*
 * Mochi: ext4 for XNU. Mounting.
 */
#include <sys/errno.h>
#include <sys/attr.h>
#include <sys/ubc.h>
#include <sys/time.h>
#include <sys/conf.h>
#include <sys/disk.h>
#include <sys/mount_internal.h>
#include <sys/vnode_internal.h>
#include <sys/buf_internal.h>
#include <libkern/libkern.h>
#include "ext4.h"

static KALLOC_TYPE_DEFINE(e4_mount_kt, struct e4_mount, KT_DEFAULT);
static LCK_GRP_DECLARE(e4_mount_grp, "ext4-mount");

int e4_mountroot(mount_t mp, vnode_t rvp, vfs_context_t ctx);
extern const struct vfsops e4_vfsops;

/* Why this volume must not be written to, or NULL. */
static const char *
why_readonly(struct e4_mount *m)
{
	if (m->sb.s_feature_incompat & E4_INCOMPAT_RECOVER) {
		return "its journal needs recovery; run e2fsck";
	}
	if (m->sb.s_last_orphan) {
		return "it has orphaned inodes; run e2fsck";
	}
	if (m->sb.s_feature_ro_compat & ~E4_RO_SUPPORTED) {
		return "it has features unknown to this driver";
	}
	return NULL;
}

static int
begin_writing(struct e4_mount *m)
{
	const char *why = why_readonly(m);
	int error;

	if (why) {
		printf("ext4: cannot write to this volume: %s\n", why);
		return EROFS;
	}
	if (!(m->sb.s_state & E4_STATE_VALID)) {
		printf("ext4: warning: volume was not unmounted cleanly; run e2fsck\n");
	}
	struct timeval tv;
	microtime(&tv);
	m->was_clean = m->sb.s_state & E4_STATE_VALID;
	m->sb.s_state &= ~E4_STATE_VALID;
	m->sb.s_mtime = (uint32_t)tv.tv_sec;
	m->sb.s_mnt_count++;
	if ((error = e4_write_super(m, true)) == 0) {
		m->ro = false;
	}
	return error;
}

static int
sync_cb(vnode_t vp, void *arg)
{
	struct e4_node *n = VTOE4N(vp);
	if (n) {
		int error = e4_sync_node(n, *(bool *)arg);
		if (error) {
			printf("ext4: writing inode %u: error %d\n", n->ino, error);
		}
	}
	return VNODE_RETURNED;
}

static int
sync_all(struct e4_mount *m, bool wait)
{
	int error = 0;

	if (m->ro) {
		return 0;
	}
	vnode_iterate(m->mp, 0, sync_cb, &wait);
	if (m->sb_dirty) {
		error = e4_write_super(m, wait);
	}
	buf_flushdirtyblks(m->devvp, wait, 0, "e4sync");
	return error;
}

static int
end_writing(struct e4_mount *m)
{
	int error = sync_all(m, true);

	if (!m->ro) {
		if (m->was_clean && error == 0) {
			m->sb.s_state |= E4_STATE_VALID;
		}
		int e2 = e4_write_super(m, true);
		error = error ? error : e2;
		buf_flushdirtyblks(m->devvp, 1, 0, "e4umount");
		m->ro = true;
	}
	return error;
}

static void
free_mount(struct e4_mount *m)
{
	if (m->gd) {
		kfree_data(m->gd, m->ngroups * sizeof(struct e4_gd));
	}
	lck_rw_destroy(&m->ns, &e4_mount_grp);
	lck_mtx_destroy(&m->alloc, &e4_mount_grp);
	lck_mtx_destroy(&m->hashlock, &e4_mount_grp);
	zfree(e4_mount_kt, m);
}

static int
e4_mount(mount_t mp, vnode_t devvp, __unused user_addr_t data, vfs_context_t ctx)
{
	struct e4_mount *m;
	int error;

	if (vfs_isupdate(mp)) {
		m = VFSTOE4(mp);
		if (m->ro && vfs_iswriteupgrade(mp)) {
			return begin_writing(m);
		}
		if (!m->ro && vfs_isrdonly(mp)) {
			error = vflush(mp, NULLVP, WRITECLOSE | (vfs_isforce(mp) ? FORCECLOSE : 0));
			return error ? error : end_writing(m);
		}
		return 0;
	}

	/* All metadata I/O is addressed in units of 512 bytes. */
	uint32_t secsize = 0;
	if (VNOP_IOCTL(devvp, DKIOCGETBLOCKSIZE, (caddr_t)&secsize, 0, ctx) || secsize != 512) {
		printf("ext4: unsupported sector size %u\n", secsize);
		return ENXIO;
	}

	m = zalloc_flags(e4_mount_kt, Z_WAITOK | Z_ZERO | Z_NOFAIL);
	m->mp = mp;
	m->devvp = devvp;
	m->dev = vnode_specrdev(devvp);
	m->ro = true;
	lck_rw_init(&m->ns, &e4_mount_grp, LCK_ATTR_NULL);
	lck_mtx_init(&m->alloc, &e4_mount_grp, LCK_ATTR_NULL);
	lck_mtx_init(&m->hashlock, &e4_mount_grp, LCK_ATTR_NULL);

	error = e4_load(m);
	if (error == 0 && !vfs_isrdonly(mp)) {
		error = begin_writing(m);
	}
	if (error) {
		buf_invalidateblks(devvp, 0, 0, 0);
		free_mount(m);
		return error;
	}

	vfs_setfsprivate(mp, m);
	vfs_setflags(mp, MNT_LOCAL);
	vfs_setlocklocal(mp);
	struct vfsstatfs *sfs = vfs_statfs(mp);
	sfs->f_fsid.val[0] = (int32_t)m->dev;
	sfs->f_fsid.val[1] = vfs_typenum(mp);
	sfs->f_bsize = m->bs;
	sfs->f_iosize = 128 * 1024;
	return 0;
}

int
e4_mountroot(mount_t mp, vnode_t rvp, vfs_context_t ctx)
{
	int error = e4_mount(mp, rvp, USER_ADDR_NULL, ctx);

	if (error == 0) {
		struct e4_mount *m = VFSTOE4(mp);
		printf("ext4: root volume \"%.16s\", %llu blocks of %u bytes\n",
		    m->sb.s_volume_name, m->nblocks, m->bs);
		(void)vfs_update_vfsstat(mp, ctx, VFS_KERNEL_EVENT);
	}
	return error;
}

static int
e4_unmount(mount_t mp, int mntflags, __unused vfs_context_t ctx)
{
	struct e4_mount *m = VFSTOE4(mp);
	const bool force = mntflags & MNT_FORCE;
	int error = vflush(mp, NULLVP, force ? FORCECLOSE : 0);

	if (error && !force) {
		return error;
	}
	error = end_writing(m);
	if (error) {
		printf("ext4: unmount: error %d\n", error);
		if (!force) {
			return error;
		}
	}
	buf_invalidateblks(m->devvp, BUF_WRITE_DATA, 0, 0);
	vfs_setfsprivate(mp, NULL);
	free_mount(m);
	return 0;
}

static int
e4_root(mount_t mp, vnode_t *vpp, __unused vfs_context_t ctx)
{
	return e4_vget(VFSTOE4(mp), E4_ROOT_INO, NULLVP, NULL, vpp);
}

static int
e4_vfs_vget(mount_t mp, ino64_t ino, vnode_t *vpp, __unused vfs_context_t ctx)
{
	/* Asked for with numbers from user space: do not read free inodes. */
	return ino > UINT32_MAX ? ENOENT : e4_vget(VFSTOE4(mp), (uint32_t)ino, NULLVP, NULL, vpp);
}

static int
e4_vfs_getattr(mount_t mp, struct vfs_attr *fa, __unused vfs_context_t ctx)
{
	struct e4_mount *m = VFSTOE4(mp);

	lck_mtx_lock(&m->alloc);
	uint64_t nfree = m->sb.s_free_blocks_lo | (uint64_t)m->sb.s_free_blocks_hi << 32;
	uint64_t resv = m->sb.s_r_blocks_lo | (uint64_t)m->sb.s_r_blocks_hi << 32;
	uint32_t nifree = m->sb.s_free_inodes;
	lck_mtx_unlock(&m->alloc);

	VFSATTR_RETURN(fa, f_bsize, m->bs);
	VFSATTR_RETURN(fa, f_iosize, 128 * 1024);
	VFSATTR_RETURN(fa, f_blocks, m->nblocks);
	VFSATTR_RETURN(fa, f_bfree, nfree);
	VFSATTR_RETURN(fa, f_bavail, nfree > resv ? nfree - resv : 0);
	VFSATTR_RETURN(fa, f_bused, m->nblocks - nfree);
	VFSATTR_RETURN(fa, f_files, m->sb.s_inodes_count);
	VFSATTR_RETURN(fa, f_ffree, nifree);
	VFSATTR_RETURN(fa, f_objcount, m->sb.s_inodes_count - nifree);
	VFSATTR_RETURN(fa, f_maxobjcount, m->sb.s_inodes_count);
	VFSATTR_RETURN(fa, f_fssubtype, 0);
	VFSATTR_RETURN(fa, f_signature, E4_MAGIC);
	if (VFSATTR_IS_ACTIVE(fa, f_vol_name)) {
		strlcpy(fa->f_vol_name, "", MAXPATHLEN);
		strncpy(fa->f_vol_name, m->sb.s_volume_name, sizeof(m->sb.s_volume_name));
		fa->f_vol_name[sizeof(m->sb.s_volume_name)] = '\0';
		VFSATTR_SET_SUPPORTED(fa, f_vol_name);
	}
	if (VFSATTR_IS_ACTIVE(fa, f_uuid)) {
		memcpy(fa->f_uuid, m->sb.s_uuid, sizeof(fa->f_uuid));
		VFSATTR_SET_SUPPORTED(fa, f_uuid);
	}
	if (VFSATTR_IS_ACTIVE(fa, f_capabilities)) {
		vol_capabilities_attr_t *c = &fa->f_capabilities;
		memset(c, 0, sizeof(*c));
		c->capabilities[VOL_CAPABILITIES_FORMAT] = VOL_CAP_FMT_SYMBOLICLINKS |
		    VOL_CAP_FMT_HARDLINKS | VOL_CAP_FMT_SPARSE_FILES |
		    VOL_CAP_FMT_CASE_SENSITIVE | VOL_CAP_FMT_CASE_PRESERVING |
		    VOL_CAP_FMT_FAST_STATFS | VOL_CAP_FMT_2TB_FILESIZE;
		c->valid[VOL_CAPABILITIES_FORMAT] =
		    c->capabilities[VOL_CAPABILITIES_FORMAT] | VOL_CAP_FMT_JOURNAL_ACTIVE;
		c->capabilities[VOL_CAPABILITIES_INTERFACES] = VOL_CAP_INT_ADVLOCK | VOL_CAP_INT_FLOCK;
		c->valid[VOL_CAPABILITIES_INTERFACES] = VOL_CAP_INT_ADVLOCK | VOL_CAP_INT_FLOCK |
		    VOL_CAP_INT_EXTENDED_ATTR | VOL_CAP_INT_NAMEDSTREAMS;
		VFSATTR_SET_SUPPORTED(fa, f_capabilities);
	}
	return 0;
}

static int
e4_sync(mount_t mp, int waitfor, __unused vfs_context_t ctx)
{
	return sync_all(VFSTOE4(mp), waitfor == MNT_WAIT);
}

static int
e4_start(__unused mount_t mp, __unused int flags, __unused vfs_context_t ctx)
{
	return 0;
}

static int
e4_init(__unused struct vfsconf *vfc)
{
	return 0;
}

const struct vfsops e4_vfsops = {
	.vfs_mount = e4_mount,
	.vfs_start = e4_start,
	.vfs_unmount = e4_unmount,
	.vfs_root = e4_root,
	.vfs_getattr = e4_vfs_getattr,
	.vfs_sync = e4_sync,
	.vfs_vget = e4_vfs_vget,
	.vfs_init = e4_init,
};
