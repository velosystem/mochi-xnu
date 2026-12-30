/*
 * Mochi: ext4 for XNU. Vnode operations.
 */
#include <sys/errno.h>
#include <sys/stat.h>
#include <sys/dirent.h>
#include <sys/namei.h>
#include <sys/ubc.h>
#include <sys/uio.h>
#include <sys/unistd.h>
#include <sys/kauth.h>
#include <sys/mount_internal.h>
#include <sys/vnode_internal.h>
#include <sys/buf_internal.h>
#include <libkern/libkern.h>
#include <vfs/vfs_support.h>
#include "ext4.h"

KALLOC_TYPE_DEFINE(e4_node_kt, struct e4_node, KT_DEFAULT);
static LCK_GRP_DECLARE(e4_node_grp, "ext4-node");

int(**e4_vnodeop_p)(void *);

/* ---- Finding and making vnodes ------------------------------------------ */

static uint8_t
type_to_ft(enum vtype t)
{
	switch (t) {
	case VREG: return 1;
	case VDIR: return 2;
	case VSOCK: return 6;
	case VLNK: return 7;
	default: return 0;
	}
}

static struct e4_node *
node_alloc(struct e4_mount *m, uint32_t ino)
{
	struct e4_node *n = zalloc_flags(e4_node_kt, Z_WAITOK | Z_ZERO | Z_NOFAIL);
	n->m = m;
	n->ino = ino;
	n->flags = N_CREATING;
	lck_rw_init(&n->rw, &e4_node_grp, LCK_ATTR_NULL);
	lck_mtx_init(&n->map, &e4_node_grp, LCK_ATTR_NULL);
	return n;
}

static void
node_free(struct e4_node *n)
{
	lck_rw_destroy(&n->rw, &e4_node_grp);
	lck_mtx_destroy(&n->map, &e4_node_grp);
	zfree(e4_node_kt, n);
}

static void
node_unhash(struct e4_node *n)
{
	lck_mtx_lock(&n->m->hashlock);
	LIST_REMOVE(n, link);
	if (n->flags & N_WANTED) {
		wakeup(n);
	}
	lck_mtx_unlock(&n->m->hashlock);
}

/* Makes the vnode of a node that is in the hash table and has its inode. */
static int
node_vnode(struct e4_node *n, vnode_t dvp, struct componentname *cnp)
{
	struct vnode_fsparam p = {
		.vnfs_mp = n->m->mp,
		.vnfs_vtype = vnode_iftovt(n->di.i_mode),
		.vnfs_str = "ext4",
		.vnfs_dvp = dvp,
		.vnfs_fsnode = n,
		.vnfs_vops = e4_vnodeop_p,
		.vnfs_markroot = n->ino == E4_ROOT_INO,
		.vnfs_filesize = n->size,
		.vnfs_cnp = cnp,
		.vnfs_flags = cnp && (cnp->cn_flags & MAKEENTRY) ? 0 : VNFS_NOCACHE,
	};
	vnode_t vp;
	int error = vnode_create(VNCREATE_FLAVOR, VCREATESIZE, &p, &vp);

	if (error) {
		return error;
	}
	lck_mtx_lock(&n->m->hashlock);
	n->vp = vp;
	if (n->flags & N_WANTED) {
		wakeup(n);
	}
	n->flags = 0;
	lck_mtx_unlock(&n->m->hashlock);
	return 0;
}

/* Gets the vnode of an inode, with an iocount. */
int
e4_vget(struct e4_mount *m, uint32_t ino, vnode_t dvp, struct componentname *cnp, vnode_t *vpp)
{
	struct e4_hashhead *head = &m->hash[ino % E4_HASH_SIZE];
	struct e4_node *n;
	int error;

	*vpp = NULLVP;
	if (ino == 0 || ino > m->sb.s_inodes_count) {
		return EIO;
	}
again:
	lck_mtx_lock(&m->hashlock);
	LIST_FOREACH(n, head, link) {
		if (n->ino != ino) {
			continue;
		}
		if (n->flags & N_CREATING) {
			n->flags |= N_WANTED;
			msleep(n, &m->hashlock, PDROP | PINOD, "e4vget", NULL);
			goto again;
		}
		vnode_t vp = n->vp;
		uint32_t vid = vnode_vid(vp);
		lck_mtx_unlock(&m->hashlock);
		if (vnode_getwithvid(vp, vid) != 0) {
			goto again;     /* it was being reclaimed */
		}
		if (cnp && (cnp->cn_flags & MAKEENTRY)) {
			cache_enter(dvp, vp, cnp);
		}
		*vpp = vp;
		return 0;
	}
	/* The lock is dropped to allocate, so look again afterwards. */
	lck_mtx_unlock(&m->hashlock);
	struct e4_node *nn = node_alloc(m, ino);
	lck_mtx_lock(&m->hashlock);
	LIST_FOREACH(n, head, link) {
		if (n->ino == ino) {
			lck_mtx_unlock(&m->hashlock);
			node_free(nn);
			goto again;
		}
	}
	n = nn;
	LIST_INSERT_HEAD(head, n, link);
	lck_mtx_unlock(&m->hashlock);

	error = e4_inode_read(n);
	if (error == 0) {
		n->newsize = n->size;
		switch (vnode_iftovt(n->di.i_mode)) {
		case VREG: case VDIR: case VLNK: case VSOCK:
			if ((n->di.i_flags & (E4_FL_ENCRYPT | E4_FL_INLINE_DATA)) == 0) {
				error = node_vnode(n, dvp, cnp);
				break;
			}
			OS_FALLTHROUGH;
		default:                /* devices are the business of devfs */
			error = ENOTSUP;
		}
	}
	if (error) {
		node_unhash(n);
		node_free(n);
		return error;
	}
	*vpp = n->vp;
	return 0;
}

/* Gives back everything that a deleted inode owned. */
static void
node_destroy(struct e4_node *n)
{
	const bool dir = S_ISDIR(n->di.i_mode);
	struct timeval tv;
	int error = 0;

	lck_mtx_lock(&n->map);
	if (n->di.i_flags & E4_FL_EXTENTS) {
		error = e4_truncate_blocks(n, 0);
	}
	if (error == 0) {
		error = e4_xattr_release(n);
	}
	e4_set_size(n, 0);
	microtime(&tv);
	n->di.i_dtime = (uint32_t)tv.tv_sec;
	if (error == 0) {
		error = e4_inode_write(n, false);
	}
	lck_mtx_unlock(&n->map);
	/* On an error the inode stays allocated, for e2fsck to deal with. */
	node_unhash(n);
	if (error == 0) {
		error = e4_ifree(n->m, n->ino, dir);
	}
	if (error) {
		printf("ext4: could not free inode %u: %d\n", n->ino, error);
	}
}

static int
e4_inactive(struct vnop_inactive_args *ap)
{
	struct e4_node *n = VTOE4N(ap->a_vp);

	if (n && n->di.i_links == 0) {
		if (vnode_isreg(ap->a_vp)) {
			ubc_setsize(ap->a_vp, 0);
		}
		vnode_recycle(ap->a_vp);
	}
	return 0;
}

static int
e4_reclaim(struct vnop_reclaim_args *ap)
{
	struct e4_node *n = VTOE4N(ap->a_vp);

	if (n == NULL) {
		return 0;
	}
	if (n->di.i_links == 0 && !n->m->ro) {
		node_destroy(n);
	} else {
		node_unhash(n);
	}
	vnode_clearfsnode(ap->a_vp);
	node_free(n);
	return 0;
}

/* ---- Names ------------------------------------------------------------------ */

static int
e4_lookup(struct vnop_lookup_args *ap)
{
	struct componentname *cnp = ap->a_cnp;
	vnode_t dvp = ap->a_dvp;
	struct e4_node *d = VTOE4N(dvp);
	struct e4_mount *m = d->m;
	uint32_t ino;
	int error;

	*ap->a_vpp = NULLVP;
	if (cnp->cn_namelen > E4_NAME_MAX) {
		return ENAMETOOLONG;
	}
	if (cnp->cn_namelen == 1 && cnp->cn_nameptr[0] == '.') {
		if ((error = vnode_get(dvp)) == 0) {
			*ap->a_vpp = dvp;
		}
		return error;
	}

	lck_rw_lock_shared(&m->ns);
	error = e4_dir_lookup(d, cnp->cn_nameptr, cnp->cn_namelen, &ino, NULL);
	if (error == 0) {
		/* `..` must not be entered as a child of this directory. */
		if (cnp->cn_flags & ISDOTDOT) {
			error = e4_vget(m, ino, NULLVP, NULL, ap->a_vpp);
		} else {
			error = e4_vget(m, ino, dvp, cnp, ap->a_vpp);
		}
	} else if (error == ENOENT && (cnp->cn_flags & ISLASTCN) &&
	    (cnp->cn_nameiop == CREATE || cnp->cn_nameiop == RENAME)) {
		error = m->ro ? EROFS : EJUSTRETURN;
	}
	lck_rw_unlock_shared(&m->ns);
	return error;
}

/* Checks that a name still leads to `vp`. Call with `ns` held. */
static int
check_name(struct e4_node *d, struct componentname *cnp, struct e4_node *n)
{
	uint32_t ino;
	int error = e4_dir_lookup(d, cnp->cn_nameptr, cnp->cn_namelen, &ino, NULL);
	return error ? error : ino == n->ino ? 0 : ENOENT;
}

/*
 * Changes a link count and writes the inode. A directory with 65000 or more
 * links has a count of 1, which means "too many to count".
 */
static int
add_links(struct e4_node *n, int delta)
{
	int error;

	lck_mtx_lock(&n->map);
	if (S_ISDIR(n->di.i_mode) && n->di.i_links == 1) {
		/* leave it */
	} else if (S_ISDIR(n->di.i_mode) && n->di.i_links + delta >= E4_LINK_MAX) {
		n->di.i_links = 1;
	} else {
		n->di.i_links += delta;
	}
	e4_touch(n, false, false, true);
	error = e4_inode_write(n, false);
	lck_mtx_unlock(&n->map);
	return error;
}

static int
make_node(vnode_t dvp, vnode_t *vpp, struct componentname *cnp,
    struct vnode_attr *vap, enum vtype type, const char *target)
{
	struct e4_node *d = VTOE4N(dvp), *n;
	struct e4_mount *m = d->m;
	const bool dir = type == VDIR;
	uint32_t ino = 0;
	uint64_t blk;
	uint32_t run;
	int error;

	*vpp = NULLVP;
	if (m->ro) {
		return EROFS;
	}
	if (cnp->cn_namelen > E4_NAME_MAX) {
		return ENAMETOOLONG;
	}
	size_t tlen = target ? strlen(target) : 0;
	if (target && (tlen == 0 || tlen >= m->bs)) {
		return tlen ? ENAMETOOLONG : EINVAL;
	}

	lck_rw_lock_exclusive(&m->ns);
	if (d->di.i_links == 0) {
		error = ENOENT;
		goto out;
	}
	error = e4_dir_lookup(d, cnp->cn_nameptr, cnp->cn_namelen, &ino, NULL);
	if (error != ENOENT) {
		error = error ? error : EEXIST;
		goto out;
	}
	if ((error = e4_ialloc(m, d->ino, dir, &ino)) != 0) {
		goto out;
	}

	n = node_alloc(m, ino);
	n->di.i_mode = (uint16_t)(vnode_vttoif(type) |
	    (VATTR_IS_ACTIVE(vap, va_mode) ? vap->va_mode & ALLPERMS : 0777));
	uint32_t uid = VATTR_IS_ACTIVE(vap, va_uid) ? vap->va_uid : 0;
	uint32_t gid = VATTR_IS_ACTIVE(vap, va_gid) ? vap->va_gid : 0;
	n->di.i_uid = (uint16_t)uid;
	n->di.i_uid_hi = (uint16_t)(uid >> 16);
	n->di.i_gid = (uint16_t)gid;
	n->di.i_gid_hi = (uint16_t)(gid >> 16);
	n->di.i_links = dir ? 2 : 1;
	n->di.i_generation = (uint32_t)random();
	if (m->isize > 128) {
		n->di.i_extra_isize = 32;
	}
	e4_touch(n, true, true, true);
	if (n->di.i_extra_isize) {
		n->di.i_crtime = n->di.i_mtime;
		n->di.i_crtime_extra = n->di.i_mtime_extra;
	}
	if (target && tlen < sizeof(n->di.i_block)) {
		memcpy(n->di.i_block, target, tlen);
		e4_set_size(n, tlen);
	} else if (type != VSOCK) {
		struct e4_ehdr *eh = (struct e4_ehdr *)n->di.i_block;
		eh->eh_magic = E4_EXT_MAGIC;
		eh->eh_max = 4;
		n->di.i_flags = E4_FL_EXTENTS;
	}
	lck_mtx_lock(&m->hashlock);
	LIST_INSERT_HEAD(&m->hash[ino % E4_HASH_SIZE], n, link);
	lck_mtx_unlock(&m->hashlock);

	/* The first write also sets the checksum seed that the rest needs. */
	lck_mtx_lock(&n->map);
	error = e4_inode_write(n, false);
	if (error == 0 && target && tlen >= sizeof(n->di.i_block)) {
		error = e4_alloc_range(n, 0, m->bs, false);
		if (error == 0 && (error = e4_bmap(n, 0, &blk, &run, NULL)) == 0) {
			buf_t bp = e4_getblk(m, blk);
			memcpy((void *)buf_dataptr(bp), target, tlen);
			buf_markinvalid(bp);
			error = (int)buf_bwrite(bp);
		}
		if (error == 0) {
			e4_set_size(n, tlen);
			error = e4_inode_write(n, false);
		}
	}
	lck_mtx_unlock(&n->map);
	if (error == 0 && dir) {
		error = e4_dir_init(n, d->ino);
	}
	n->newsize = n->size;
	if (error == 0) {
		error = node_vnode(n, dvp, cnp);
	}
	if (error) {
		n->di.i_links = 0;
		node_destroy(n);
		node_free(n);
		goto out;
	}

	error = e4_dir_add(d, cnp->cn_nameptr, cnp->cn_namelen, ino, type_to_ft(type));
	if (error == 0 && dir) {
		error = add_links(d, 1);
	}
	if (error) {
		cache_purge(n->vp);
		n->di.i_links = 0;
		vnode_recycle(n->vp);
		vnode_put(n->vp);
		goto out;
	}
	cache_purge_negatives(dvp);
	*vpp = n->vp;
out:
	lck_rw_unlock_exclusive(&m->ns);
	return error;
}

static int
e4_create(struct vnop_create_args *ap)
{
	enum vtype type = ap->a_vap->va_type;

	if (type != VREG && type != VSOCK) {
		return ENOTSUP;
	}
	return make_node(ap->a_dvp, ap->a_vpp, ap->a_cnp, ap->a_vap, type, NULL);
}

static int
e4_mkdir(struct vnop_mkdir_args *ap)
{
	return make_node(ap->a_dvp, ap->a_vpp, ap->a_cnp, ap->a_vap, VDIR, NULL);
}

static int
e4_symlink(struct vnop_symlink_args *ap)
{
	return make_node(ap->a_dvp, ap->a_vpp, ap->a_cnp, ap->a_vap, VLNK, ap->a_target);
}

static int
e4_link(struct vnop_link_args *ap)
{
	struct componentname *cnp = ap->a_cnp;
	struct e4_node *d = VTOE4N(ap->a_tdvp), *n = VTOE4N(ap->a_vp);
	struct e4_mount *m = d->m;
	uint32_t ino;
	int error;

	if (m->ro) {
		return EROFS;
	}
	if (vnode_isdir(ap->a_vp)) {
		return EPERM;
	}
	if (cnp->cn_namelen > E4_NAME_MAX) {
		return ENAMETOOLONG;
	}
	lck_rw_lock_exclusive(&m->ns);
	if (d->di.i_links == 0 || n->di.i_links == 0) {
		error = ENOENT;
	} else if (n->di.i_links >= E4_LINK_MAX) {
		error = EMLINK;
	} else {
		error = e4_dir_lookup(d, cnp->cn_nameptr, cnp->cn_namelen, &ino, NULL);
		error = error == 0 ? EEXIST : error == ENOENT ? 0 : error;
	}
	if (error == 0 && (error = add_links(n, 1)) == 0) {
		error = e4_dir_add(d, cnp->cn_nameptr, cnp->cn_namelen, n->ino,
		    type_to_ft(vnode_vtype(ap->a_vp)));
		if (error) {
			add_links(n, -1);
		}
	}
	lck_rw_unlock_exclusive(&m->ns);
	return error;
}

static int
e4_remove(struct vnop_remove_args *ap)
{
	struct e4_node *d = VTOE4N(ap->a_dvp), *n = VTOE4N(ap->a_vp);
	struct e4_mount *m = d->m;
	int error;

	if (m->ro) {
		return EROFS;
	}
	if (vnode_isdir(ap->a_vp)) {
		return EPERM;
	}
	if ((ap->a_flags & VNODE_REMOVE_NODELETEBUSY) && vnode_isinuse(ap->a_vp, 0)) {
		return EBUSY;
	}
	lck_rw_lock_exclusive(&m->ns);
	error = check_name(d, ap->a_cnp, n);
	if (error == 0) {
		error = e4_dir_remove(d, ap->a_cnp->cn_nameptr, ap->a_cnp->cn_namelen);
	}
	if (error == 0) {
		cache_purge(ap->a_vp);
		error = add_links(n, -1);
	}
	lck_rw_unlock_exclusive(&m->ns);
	return error;
}

static int
e4_rmdir(struct vnop_rmdir_args *ap)
{
	struct e4_node *d = VTOE4N(ap->a_dvp), *n = VTOE4N(ap->a_vp);
	struct e4_mount *m = d->m;
	bool empty = false;
	int error;

	if (m->ro) {
		return EROFS;
	}
	if (d == n) {
		return EINVAL;
	}
	lck_rw_lock_exclusive(&m->ns);
	error = check_name(d, ap->a_cnp, n);
	if (error == 0) {
		error = e4_dir_isempty(n, &empty);
	}
	if (error == 0 && !empty) {
		error = ENOTEMPTY;
	}
	if (error == 0) {
		error = e4_dir_remove(d, ap->a_cnp->cn_nameptr, ap->a_cnp->cn_namelen);
	}
	if (error == 0) {
		cache_purge(ap->a_vp);
		n->di.i_links = 0;
		add_links(n, 0);
		error = add_links(d, -1);
	}
	lck_rw_unlock_exclusive(&m->ns);
	return error;
}

/* Is directory `ino` the directory `d`, or anywhere above it? */
static int
is_ancestor(struct e4_mount *m, uint32_t ino, struct e4_node *d, bool *yes)
{
	uint32_t cur = d->ino;
	int error = 0;

	*yes = cur == ino;
	while (error == 0 && !*yes && cur != E4_ROOT_INO) {
		vnode_t vp;
		uint32_t up = 0;
		if ((error = e4_vget(m, cur, NULLVP, NULL, &vp)) != 0) {
			break;
		}
		error = e4_dir_lookup(VTOE4N(vp), "..", 2, &up, NULL);
		vnode_put(vp);
		if (up == cur) {
			error = EIO;
		}
		cur = up;
		*yes = cur == ino;
	}
	return error;
}

static int
e4_rename(struct vnop_rename_args *ap)
{
	struct componentname *fcnp = ap->a_fcnp, *tcnp = ap->a_tcnp;
	struct e4_node *fd = VTOE4N(ap->a_fdvp), *td = VTOE4N(ap->a_tdvp);
	struct e4_node *f = VTOE4N(ap->a_fvp), *t = ap->a_tvp ? VTOE4N(ap->a_tvp) : NULL;
	struct e4_mount *m = fd->m;
	const bool dir = vnode_isdir(ap->a_fvp);
	const uint8_t ft = type_to_ft(vnode_vtype(ap->a_fvp));
	uint32_t ino;
	bool yes;
	int error;

	if (m->ro) {
		return EROFS;
	}
	if (tcnp->cn_namelen > E4_NAME_MAX) {
		return ENAMETOOLONG;
	}
	if (f->ino == E4_ROOT_INO || f == fd || t == td) {
		return EINVAL;
	}

	lck_rw_lock_exclusive(&m->ns);
	if ((error = check_name(fd, fcnp, f)) != 0) {
		goto out;
	}
	if (td->di.i_links == 0) {
		error = ENOENT;
		goto out;
	}
	error = e4_dir_lookup(td, tcnp->cn_nameptr, tcnp->cn_namelen, &ino, NULL);
	if (error && error != ENOENT) {
		goto out;
	}
	if ((error == 0) != (t != NULL) || (t && t->ino != ino)) {
		error = ERECYCLE;       /* the target changed: look it up again */
		goto out;
	}
	error = 0;
	if (t == f) {
		goto out;               /* two links to one file: nothing to do */
	}
	if (dir && fd != td) {
		if ((error = is_ancestor(m, f->ino, td, &yes)) != 0) {
			goto out;
		}
		if (yes) {
			error = EINVAL;
			goto out;
		}
	}
	if (t) {
		const bool tdir = vnode_isdir(ap->a_tvp);
		if (dir != tdir) {
			error = dir ? ENOTDIR : EISDIR;
			goto out;
		}
		if (tdir && ((error = e4_dir_isempty(t, &yes)) != 0 || !yes)) {
			error = error ? error : ENOTEMPTY;
			goto out;
		}
		error = e4_dir_replace(td, tcnp->cn_nameptr, tcnp->cn_namelen, f->ino, ft);
		if (error) {
			goto out;
		}
		cache_purge(ap->a_tvp);
		if (tdir) {
			t->di.i_links = 0;
			add_links(t, 0);
			add_links(td, -1);
		} else {
			add_links(t, -1);
		}
	} else {
		error = e4_dir_add(td, tcnp->cn_nameptr, tcnp->cn_namelen, f->ino, ft);
		if (error) {
			goto out;
		}
	}
	cache_purge(ap->a_fvp);
	cache_purge_negatives(ap->a_tdvp);
	error = e4_dir_remove(fd, fcnp->cn_nameptr, fcnp->cn_namelen);
	if (error == 0 && dir && fd != td) {
		error = e4_dir_replace(f, "..", 2, td->ino, 2);
		add_links(fd, -1);
		add_links(td, 1);
	}
	if (error == 0) {
		error = add_links(f, 0);        /* for the change time */
	}
out:
	lck_rw_unlock_exclusive(&m->ns);
	return error;
}

static int
e4_readdir(struct vnop_readdir_args *ap)
{
	static const uint8_t ft_to_dt[8] = {
		DT_UNKNOWN, DT_REG, DT_DIR, DT_CHR, DT_BLK, DT_FIFO, DT_SOCK, DT_LNK
	};
	struct e4_node *d = VTOE4N(ap->a_vp);
	struct e4_mount *m = d->m;
	uint64_t pos = uio_offset(ap->a_uio);
	int count = 0, error = 0;

	if (ap->a_flags & (VNODE_READDIR_EXTENDED | VNODE_READDIR_REQSEEKOFF)) {
		return EINVAL;          /* the VFS layer converts */
	}
	if (uio_offset(ap->a_uio) < 0) {
		return EINVAL;
	}
	/* Collected first, so that no lock is held if copying out faults. */
	size_t cap = (size_t)MIN(uio_resid(ap->a_uio), 32768), used = 0;
	if (cap < 12) {
		return EINVAL;
	}
	uint8_t *out = kalloc_data(cap, Z_WAITOK | Z_ZERO);
	bool full = false;

	lck_rw_lock_shared(&m->ns);
	while (pos < d->size && !full) {
		uint32_t l = (uint32_t)(pos / m->bs);
		uint64_t base = (uint64_t)l * m->bs;
		buf_t bp;
		if ((error = e4_dir_bread(d, l, &bp)) != 0) {
			break;
		}
		uint8_t *b = (uint8_t *)buf_dataptr(bp);
		struct e4_dirent *de;
		for (uint32_t off = 0; off < m->bs; off += de->rec_len) {
			de = (struct e4_dirent *)(b + off);
			if (base + off < pos || de->inode == 0) {
				continue;       /* removals may have merged entries */
			}
			struct dirent *o = (struct dirent *)(out + used);
			size_t len = (offsetof(struct dirent, d_name) + de->name_len + 1 + 3) & ~3ul;
			if (used + len > cap) {
				pos = base + off;
				full = true;
				break;
			}
			o->d_ino = de->inode;
			o->d_reclen = (uint16_t)len;
			o->d_type = de->file_type < 8 ? ft_to_dt[de->file_type] : DT_UNKNOWN;
			o->d_namlen = de->name_len;
			memcpy(o->d_name, de->name, de->name_len);
			used += len;
			count++;
		}
		buf_brelse(bp);
		if (!full) {
			pos = base + m->bs;
		}
	}
	bool eof = pos >= d->size;
	lck_rw_unlock_shared(&m->ns);

	if (error == 0 && used == 0 && full) {
		error = EINVAL;
	}
	if (error == 0 && used) {
		error = uiomove((caddr_t)out, (int)used, ap->a_uio);
	}
	kfree_data(out, cap);
	if (error == 0) {
		uio_setoffset(ap->a_uio, pos);
		if (ap->a_eofflag) {
			*ap->a_eofflag = eof;
		}
		if (ap->a_numdirent) {
			*ap->a_numdirent = count;
		}
	}
	return error;
}

static int
e4_readlink(struct vnop_readlink_args *ap)
{
	struct e4_node *n = VTOE4N(ap->a_vp);
	struct e4_mount *m = n->m;
	uint64_t blk;
	uint32_t run;
	buf_t bp;
	int error;

	if (!vnode_islnk(ap->a_vp)) {
		return EINVAL;
	}
	if (n->size < sizeof(n->di.i_block)) {
		return uiomove((caddr_t)n->di.i_block, (int)n->size, ap->a_uio);
	}
	if (n->size > m->bs) {
		return EIO;
	}
	lck_mtx_lock(&n->map);
	error = e4_bmap(n, 0, &blk, &run, NULL);
	lck_mtx_unlock(&n->map);
	if (error == 0) {
		error = e4_bread(m, blk, &bp);  /* fails for a hole (0) */
	}
	if (error == 0) {
		buf_markinvalid(bp);            /* data does not stay in this cache */
		error = uiomove((caddr_t)buf_dataptr(bp), (int)n->size, ap->a_uio);
		buf_brelse(bp);
	}
	return error;
}

/* ---- Attributes ---------------------------------------------------------------- */

static struct timespec
get_time(struct e4_node *n, uint32_t sec, uint32_t extra)
{
	struct timespec ts = { .tv_sec = (int32_t)sec };
	if (n->m->isize > 128 && n->di.i_extra_isize >= 32) {
		ts.tv_sec += (uint64_t)(extra & 3) << 32;
		ts.tv_nsec = extra >> 2;
	}
	return ts;
}

static void
put_time(struct e4_node *n, const struct timespec *ts, uint32_t *sec, uint32_t *extra)
{
	*sec = (uint32_t)ts->tv_sec;
	if (n->m->isize > 128 && n->di.i_extra_isize >= 32) {
		*extra = (uint32_t)ts->tv_nsec << 2 |
		    (uint32_t)(((ts->tv_sec - (int32_t)*sec) >> 32) & 3);
	}
}

static int
e4_getattr(struct vnop_getattr_args *ap)
{
	struct e4_node *n = VTOE4N(ap->a_vp);
	struct vnode_attr *vap = ap->a_vap;
	const struct e4_inode *di = &n->di;

	lck_mtx_lock(&n->map);
	VATTR_RETURN(vap, va_rdev, 0);
	VATTR_RETURN(vap, va_nlink, di->i_links);
	VATTR_RETURN(vap, va_data_size, n->size);
	VATTR_RETURN(vap, va_total_size, n->size);
	VATTR_RETURN(vap, va_data_alloc, e4_blocks(n) * 512);
	VATTR_RETURN(vap, va_total_alloc, e4_blocks(n) * 512);
	VATTR_RETURN(vap, va_iosize, MAX(n->m->bs, 4096));
	VATTR_RETURN(vap, va_mode, di->i_mode & ALLPERMS);
	VATTR_RETURN(vap, va_uid, di->i_uid | (uint32_t)di->i_uid_hi << 16);
	VATTR_RETURN(vap, va_gid, di->i_gid | (uint32_t)di->i_gid_hi << 16);
	VATTR_RETURN(vap, va_flags, (di->i_flags & E4_FL_IMMUTABLE ? SF_IMMUTABLE : 0) |
	    (di->i_flags & E4_FL_APPEND ? SF_APPEND : 0));
	VATTR_RETURN(vap, va_access_time, get_time(n, di->i_atime, di->i_atime_extra));
	VATTR_RETURN(vap, va_modify_time, get_time(n, di->i_mtime, di->i_mtime_extra));
	VATTR_RETURN(vap, va_change_time, get_time(n, di->i_ctime, di->i_ctime_extra));
	if (n->m->isize > 128 && di->i_extra_isize >= 32) {
		VATTR_RETURN(vap, va_create_time, get_time(n, di->i_crtime, di->i_crtime_extra));
	}
	VATTR_RETURN(vap, va_fileid, n->ino);
	VATTR_RETURN(vap, va_linkid, n->ino);
	VATTR_RETURN(vap, va_fsid, (uint32_t)n->m->dev);
	VATTR_RETURN(vap, va_gen, di->i_generation);
	VATTR_RETURN(vap, va_filerev, 0);
	lck_mtx_unlock(&n->map);
	return 0;
}

/* Zeroes a part of one page of the file through the page cache. */
static int
zero_in_page(struct e4_node *n, uint64_t from, uint64_t to)
{
	return cluster_write(n->vp, NULL, to, to, from, 0, IO_HEADZEROFILL);
}

/* Shortens the file. Call with `rw` held exclusive. */
static int
shrink(struct e4_node *n, uint64_t size)
{
	struct e4_mount *m = n->m;
	uint64_t end = MIN(roundup(size, (uint64_t)m->bs), n->size), blk = 0;
	uint32_t run;
	int error = 0, e2;

	/* Clear the rest of the last block, so that it cannot come back. */
	if (size < end) {
		lck_mtx_lock(&n->map);
		error = e4_bmap(n, (uint32_t)(size / m->bs), &blk, &run, NULL);
		lck_mtx_unlock(&n->map);
		if (error == 0 && blk) {
			error = zero_in_page(n, size, end);
		}
		if (error) {
			return error;
		}
	}
	n->newsize = size;
	ubc_setsize(n->vp, size);
	vnode_waitforwrites(n->vp, 0, 0, 0, "e4trunc");
	lck_mtx_lock(&n->map);
	error = e4_truncate_blocks(n, size);
	e4_set_size(n, size);
	e4_touch(n, false, true, true);
	e2 = e4_inode_write(n, false);
	lck_mtx_unlock(&n->map);
	return error ? error : e2;
}

/*
 * What a program wrote past the end through a mapping is still in the last
 * page. Clear it before the file grows over it, up to `newsize`.
 */
static int
clear_old_tail(struct e4_node *n, uint64_t newsize)
{
	uint64_t end = MIN(round_page_64(n->size), newsize);
	return n->size < end ? zero_in_page(n, n->size, end) : 0;
}

static int
e4_setattr(struct vnop_setattr_args *ap)
{
	struct e4_node *n = VTOE4N(ap->a_vp);
	struct vnode_attr *vap = ap->a_vap;
	struct e4_inode *di = &n->di;
	int error = 0;

	if (n->m->ro) {
		return EROFS;
	}
	if (VATTR_IS_ACTIVE(vap, va_data_size)) {
		uint64_t size = vap->va_data_size;
		if (!vnode_isreg(ap->a_vp)) {
			return vnode_isdir(ap->a_vp) ? EISDIR : EINVAL;
		}
		if (size > (uint64_t)n->m->bs * 0xffffffffull) {
			return EFBIG;
		}
		lck_rw_lock_exclusive(&n->rw);
		if (size < n->size) {
			error = shrink(n, size);
		} else {
			if (size > n->size) {
				n->newsize = size;
				ubc_setsize(ap->a_vp, size);
				error = clear_old_tail(n, size);
			}
			if (error == 0) {
				lck_mtx_lock(&n->map);
				e4_set_size(n, size);
				e4_touch(n, false, true, true);
				error = e4_inode_write(n, false);
				lck_mtx_unlock(&n->map);
			} else {
				n->newsize = n->size;
				ubc_setsize(ap->a_vp, n->size);
			}
		}
		lck_rw_unlock_exclusive(&n->rw);
		if (error) {
			return error;
		}
		VATTR_SET_SUPPORTED(vap, va_data_size);
	}

	lck_mtx_lock(&n->map);
	if (VATTR_IS_ACTIVE(vap, va_uid)) {
		di->i_uid = (uint16_t)vap->va_uid;
		di->i_uid_hi = (uint16_t)(vap->va_uid >> 16);
		VATTR_SET_SUPPORTED(vap, va_uid);
	}
	if (VATTR_IS_ACTIVE(vap, va_gid)) {
		di->i_gid = (uint16_t)vap->va_gid;
		di->i_gid_hi = (uint16_t)(vap->va_gid >> 16);
		VATTR_SET_SUPPORTED(vap, va_gid);
	}
	if (VATTR_IS_ACTIVE(vap, va_mode)) {
		di->i_mode = (uint16_t)((di->i_mode & S_IFMT) | (vap->va_mode & ALLPERMS));
		VATTR_SET_SUPPORTED(vap, va_mode);
	}
	if (VATTR_IS_ACTIVE(vap, va_flags)) {
		di->i_flags &= ~(E4_FL_IMMUTABLE | E4_FL_APPEND);
		if (vap->va_flags & (SF_IMMUTABLE | UF_IMMUTABLE)) {
			di->i_flags |= E4_FL_IMMUTABLE;
		}
		if (vap->va_flags & (SF_APPEND | UF_APPEND)) {
			di->i_flags |= E4_FL_APPEND;
		}
		VATTR_SET_SUPPORTED(vap, va_flags);
	}
	if (VATTR_IS_ACTIVE(vap, va_access_time)) {
		put_time(n, &vap->va_access_time, &di->i_atime, &di->i_atime_extra);
		VATTR_SET_SUPPORTED(vap, va_access_time);
	}
	if (VATTR_IS_ACTIVE(vap, va_modify_time)) {
		put_time(n, &vap->va_modify_time, &di->i_mtime, &di->i_mtime_extra);
		VATTR_SET_SUPPORTED(vap, va_modify_time);
	}
	if (VATTR_IS_ACTIVE(vap, va_create_time) && n->m->isize > 128 && di->i_extra_isize >= 32) {
		put_time(n, &vap->va_create_time, &di->i_crtime, &di->i_crtime_extra);
		VATTR_SET_SUPPORTED(vap, va_create_time);
	}
	e4_touch(n, false, false, true);
	error = e4_inode_write(n, false);
	lck_mtx_unlock(&n->map);
	return error;
}

/* ---- File contents ----------------------------------------------------------------- */

static int
e4_read(struct vnop_read_args *ap)
{
	struct e4_node *n = VTOE4N(ap->a_vp);
	int error = 0;

	if (!vnode_isreg(ap->a_vp)) {
		return vnode_isdir(ap->a_vp) ? EISDIR : EPERM;
	}
	if (uio_offset(ap->a_uio) < 0) {
		return EINVAL;
	}
	lck_rw_lock_shared(&n->rw);
	if (uio_resid(ap->a_uio) > 0 && (uint64_t)uio_offset(ap->a_uio) < n->size) {
		error = cluster_read(ap->a_vp, ap->a_uio, n->size, ap->a_ioflag);
	}
	lck_rw_unlock_shared(&n->rw);
	/* Kept in memory only: a read does not cause a write (`noatime`). */
	lck_mtx_lock(&n->map);
	e4_touch(n, true, false, false);
	lck_mtx_unlock(&n->map);
	return error;
}

static int
e4_write(struct vnop_write_args *ap)
{
	struct uio *uio = ap->a_uio;
	struct e4_node *n = VTOE4N(ap->a_vp);
	struct e4_mount *m = n->m;
	int error;

	if (m->ro) {
		return EROFS;
	}
	if (!vnode_isreg(ap->a_vp)) {
		return vnode_isdir(ap->a_vp) ? EISDIR : EPERM;
	}
	lck_rw_lock_exclusive(&n->rw);
	if (ap->a_ioflag & IO_APPEND) {
		uio_setoffset(uio, n->size);
	}
	const off_t off0 = uio_offset(uio);
	const user_ssize_t resid0 = uio_resid(uio);
	const uint64_t old = n->size, off = (uint64_t)off0, end = off + (uint64_t)resid0;
	if (off0 < 0) {
		error = EINVAL;
		goto out;
	}
	if (resid0 == 0) {
		error = 0;
		goto out;
	}
	if (end > (uint64_t)m->bs * 0xffffffffull) {
		error = EFBIG;
		goto out;
	}

	/*
	 * Space is allocated up front. A hole inside the file is zeroed on disk,
	 * because it can be read even if the copy below fails half way.
	 */
	lck_mtx_lock(&n->map);
	error = e4_alloc_range(n, off, end, off < old);
	lck_mtx_unlock(&n->map);
	if (error == 0) {
		if (end > old) {
			n->newsize = end;
			ubc_setsize(ap->a_vp, end);
			error = clear_old_tail(n, MIN(off, end));
		}
		if (error == 0) {
			error = cluster_write(ap->a_vp, uio, old, MAX(old, end), 0, 0,
			    ap->a_ioflag & ~(IO_HEADZEROFILL | IO_TAILZEROFILL));
		}
	}
	if (error) {
		/* All or nothing. */
		if (end > old) {
			ubc_setsize(ap->a_vp, old);
			vnode_waitforwrites(ap->a_vp, 0, 0, 0, "e4write");
			n->newsize = old;
			lck_mtx_lock(&n->map);
			e4_truncate_blocks(n, old);
			e4_inode_write(n, false);
			lck_mtx_unlock(&n->map);
		}
		uio_setoffset(uio, off0);
		uio_setresid(uio, resid0);
		goto out;
	}

	lck_mtx_lock(&n->map);
	if (end > old) {
		e4_set_size(n, end);
	}
	kauth_cred_t cred = vfs_context_ucred(ap->a_context);
	if ((n->di.i_mode & (S_ISUID | S_ISGID)) && !kauth_cred_issuser(cred)) {
		n->di.i_mode &= ~(S_ISUID | S_ISGID);
	}
	e4_touch(n, false, true, true);
	error = e4_inode_write(n, false);
	lck_mtx_unlock(&n->map);
	if (error == 0 && (ap->a_ioflag & IO_SYNC)) {
		error = e4_sync_node(n, true);
	}
out:
	lck_rw_unlock_exclusive(&n->rw);
	return error;
}

static int
e4_blockmap(struct vnop_blockmap_args *ap)
{
	struct e4_node *n = VTOE4N(ap->a_vp);
	struct e4_mount *m = n->m;
	const bool write = ap->a_flags & VNODE_WRITE;
	uint32_t off = (uint32_t)(ap->a_foffset % m->bs), run;
	uint64_t lblk = (uint64_t)ap->a_foffset / m->bs, blk;
	int error;

	if (ap->a_poff) {
		*(int *)ap->a_poff = 0;
	}
	if (lblk > 0xffffffffull) {
		return EFBIG;
	}
	lck_mtx_lock(&n->map);
	error = e4_bmap(n, (uint32_t)lblk, &blk, &run, NULL);
	/*
	 * A store through a mapping may have reached a hole. The cluster layer
	 * asks for whole pages: stay within the last block of the file.
	 */
	uint64_t end = MIN((uint64_t)ap->a_foffset + ap->a_size,
	    roundup(MAX(n->newsize, n->size), (uint64_t)m->bs));
	if (error == 0 && blk == 0 && write && (uint64_t)ap->a_foffset < end) {
		error = m->ro ? EROFS : e4_alloc_range(n, ap->a_foffset, end, true);
		if (error == 0) {
			error = e4_bmap(n, (uint32_t)lblk, &blk, &run, NULL);
		}
	}
	lck_mtx_unlock(&n->map);
	if (error) {
		return error;
	}
	*ap->a_bpn = blk ? (daddr64_t)(blk * m->dbpb + off / 512) : -1;
	if (ap->a_run) {
		*ap->a_run = (size_t)MIN((uint64_t)run * m->bs - off, ap->a_size);
	}
	return 0;
}

static int
e4_blktooff(struct vnop_blktooff_args *ap)
{
	*ap->a_offset = (off_t)ap->a_lblkno * VTOE4N(ap->a_vp)->m->bs;
	return 0;
}

static int
e4_offtoblk(struct vnop_offtoblk_args *ap)
{
	*ap->a_lblkno = (daddr64_t)(ap->a_offset / VTOE4N(ap->a_vp)->m->bs);
	return 0;
}

static int
e4_strategy(struct vnop_strategy_args *ap)
{
	return buf_strategy(VTOE4N(buf_vnode(ap->a_bp))->m->devvp, ap);
}

static int
e4_pagein(struct vnop_pagein_args *ap)
{
	return cluster_pagein(ap->a_vp, ap->a_pl, ap->a_pl_offset, ap->a_f_offset,
	           (int)ap->a_size, VTOE4N(ap->a_vp)->newsize, ap->a_flags);
}

static int
e4_pageout(struct vnop_pageout_args *ap)
{
	struct e4_node *n = VTOE4N(ap->a_vp);

	if (n->m->ro) {
		if (!(ap->a_flags & UPL_NOCOMMIT)) {
			ubc_upl_abort_range(ap->a_pl, ap->a_pl_offset, (upl_size_t)ap->a_size,
			    UPL_ABORT_FREE_ON_EMPTY);
		}
		return EROFS;
	}
	return cluster_pageout(ap->a_vp, ap->a_pl, ap->a_pl_offset, ap->a_f_offset,
	           (int)ap->a_size, n->newsize, ap->a_flags);
}

/* Writes the file's dirty pages, and with `wait` also everything it needs. */
int
e4_sync_node(struct e4_node *n, bool wait)
{
	vnode_t vp = n->vp;
	int error = 0;

	if (vnode_isreg(vp) && !n->m->ro) {
		cluster_push(vp, wait ? IO_SYNC : 0);
		if (ubc_getsize(vp) > 0) {
			error = ubc_msync(vp, 0, ubc_getsize(vp), NULL,
			    UBC_PUSHDIRTY | (wait ? UBC_SYNC : 0));
		}
		if (wait) {
			vnode_waitforwrites(vp, 0, 0, 0, "e4sync");
		}
	}
	return error;
}

static int
e4_fsync(struct vnop_fsync_args *ap)
{
	struct e4_node *n = VTOE4N(ap->a_vp);
	const bool wait = ap->a_waitfor == MNT_WAIT || ap->a_waitfor == MNT_DWAIT;
	int error;

	if (n == NULL || n->m->ro) {
		return 0;
	}
	error = e4_sync_node(n, wait);
	if (ap->a_waitfor == MNT_WAIT && n->di.i_links != 0) {
		/* Which metadata blocks belong to the file is not tracked. */
		buf_flushdirtyblks(n->m->devvp, 1, 0, "e4fsync");
	}
	return error;
}

static int
e4_close(struct vnop_close_args *ap)
{
	if (vnode_isreg(ap->a_vp) && (ap->a_fflag & FWRITE)) {
		cluster_push(ap->a_vp, IO_CLOSE);
	}
	return 0;
}

static int
e4_pathconf(struct vnop_pathconf_args *ap)
{
	switch (ap->a_name) {
	case _PC_LINK_MAX:              *ap->a_retval = E4_LINK_MAX; return 0;
	case _PC_NAME_MAX:              *ap->a_retval = E4_NAME_MAX; return 0;
	case _PC_PATH_MAX:              *ap->a_retval = PATH_MAX; return 0;
	case _PC_PIPE_BUF:              *ap->a_retval = PIPE_BUF; return 0;
	case _PC_CHOWN_RESTRICTED:      *ap->a_retval = 200112; return 0;
	case _PC_NO_TRUNC:              *ap->a_retval = 200112; return 0;
	case _PC_CASE_SENSITIVE:        *ap->a_retval = 1; return 0;
	case _PC_CASE_PRESERVING:       *ap->a_retval = 1; return 0;
	case _PC_FILESIZEBITS:          *ap->a_retval = 45; return 0;
	default:                        return EINVAL;
	}
}

#define OP(name, fn) { .opve_op = &vnop_##name##_desc, .opve_impl = (int (*)(void *))(void (*)(void))(fn) }
static const struct vnodeopv_entry_desc e4_vnodeop_entries[] = {
	{ .opve_op = &vnop_default_desc, .opve_impl = (int (*)(void *))(void (*)(void))vn_default_error },
	OP(lookup, e4_lookup),
	OP(create, e4_create),
	OP(open, nop_open),
	OP(close, e4_close),
	OP(getattr, e4_getattr),
	OP(setattr, e4_setattr),
	OP(read, e4_read),
	OP(write, e4_write),
	OP(ioctl, err_ioctl),
	OP(select, nop_select),
	OP(revoke, nop_revoke),
	OP(mmap, nop_mmap),
	OP(fsync, e4_fsync),
	OP(remove, e4_remove),
	OP(link, e4_link),
	OP(rename, e4_rename),
	OP(mkdir, e4_mkdir),
	OP(rmdir, e4_rmdir),
	OP(symlink, e4_symlink),
	OP(readdir, e4_readdir),
	OP(readlink, e4_readlink),
	OP(inactive, e4_inactive),
	OP(reclaim, e4_reclaim),
	OP(pathconf, e4_pathconf),
	OP(strategy, e4_strategy),
	OP(bwrite, vn_bwrite),
	OP(pagein, e4_pagein),
	OP(pageout, e4_pageout),
	OP(blktooff, e4_blktooff),
	OP(offtoblk, e4_offtoblk),
	OP(blockmap, e4_blockmap),
	{ .opve_op = NULL, .opve_impl = NULL }
};
const struct vnodeopv_desc e4_vnodeop_opv_desc = {
	.opv_desc_vector_p = &e4_vnodeop_p,
	.opv_desc_ops = e4_vnodeop_entries,
};
