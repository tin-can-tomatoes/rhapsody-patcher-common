/*
 * Finding things on a Rhapsody 5.6 disk: Apple partition map, NeXT disk label,
 * a read-only reader for Rhapsody's big-endian 4.3BSD-style UFS (FFS), and the
 * catalog of the HFS booter partition. Files are accessed through their block
 * maps (rfile_read, rfile_write), never through fixed disk offsets.
 * Everything goes through the Disk interface; all buffers are static (the Mac
 * OS 9 app has a small stack).
 */
#include "core.h"
#include "md5.h"
#include <stdio.h>
#include <string.h>

#define CHUNK_SECTORS 32U
static u8 gChunk[512 * CHUNK_SECTORS];
u32 disk_sectors_read, disk_sectors_written;
void (*disk_progress)(void);

static int dread(Disk *d, u32 lba, u32 n, u8 *buf)
{
    int err = d->read(d, lba, n, buf);
    disk_sectors_read += n;
    if (disk_progress) disk_progress();
    return err;
}

static int dwrite(Disk *d, u32 lba, u32 n, const u8 *buf)
{
    int err = d->write(d, lba, n, buf);
    disk_sectors_written += n;
    if (disk_progress) disk_progress();
    return err;
}

int disk_read_range(Disk *d, u64 off, u32 len, u8 *out)
{
    while (len) {
        u32 lba = (u32)(off >> 9), skip = (u32)off & 511U;
        u32 n = (skip + len + 511) / 512;
        u32 take;
        if ((off >> 9) > 0xFFFFFFFFULL) return E_IO;
        if (n > CHUNK_SECTORS) n = CHUNK_SECTORS;
        if (dread(d, lba, n, gChunk)) return E_IO;
        take = n * 512 - skip;
        if (take > len) take = len;
        memcpy(out, gChunk + skip, take);
        out += take; off += take; len -= take;
    }
    return E_OK;
}

/* Read-modify-write whole sectors, then read back and compare. */
int disk_write_range(Disk *d, u64 off, u32 len, const u8 *data)
{
    while (len) {
        u32 lba = (u32)(off >> 9), skip = (u32)off & 511U;
        u32 n = (skip + len + 511) / 512;
        u32 take;
        if ((off >> 9) > 0xFFFFFFFFULL) return E_IO;
        if (n > CHUNK_SECTORS) n = CHUNK_SECTORS;
        if (dread(d, lba, n, gChunk)) return E_IO;
        take = n * 512 - skip;
        if (take > len) take = len;
        memcpy(gChunk + skip, data, take);
        if (dwrite(d, lba, n, gChunk)) return E_IO;
        if (dread(d, lba, n, gChunk)) return E_IO;
        if (memcmp(gChunk + skip, data, take) != 0) return E_VERIFY;
        data += take; off += take; len -= take;
    }
    return E_OK;
}

static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static u32 be16(const u8 *p) { return ((u32)p[0] << 8) | p[1]; }

/* ---------- block maps ---------- */

#define MAX_BSIZE 16384U
static u8  gInd[2][MAX_BSIZE];            /* [0]: single indirect, [1]: double indirect */
static u64 gIndKey[2] = { ~0ULL, ~0ULL };  /* disk offset of the cached block */

/* Reads entry idx of the indirect block at fragment address frag, checking that it is in the fs. */
static int ufs_indirect(Rhap *r, int level, u32 frag, u32 idx, u32 *out)
{
    u64 off;
    if (frag == 0 || frag >= r->fsFrags || idx >= r->nindir) return E_UNEXPECTED;
    off = r->ufsBase + (u64)frag * r->fsize;
    if (gIndKey[level] != off) {
        gIndKey[level] = ~0ULL;
        if (disk_read_range(r->d, off, r->bsize, gInd[level])) return E_IO;
        gIndKey[level] = off;
    }
    *out = be32(gInd[level] + 4 * idx);
    return E_OK;
}

/*
 * Maps byte off of file f to a disk byte offset; *run is how many bytes from there
 * are contiguous on disk (to the end of the block or extent, at most to the end of
 * the file). Holes, addresses outside the file system and offsets past the end are
 * errors (E_UNEXPECTED).
 */
static int rfile_map(Rhap *r, const RFile *f, u32 off, u64 *disk, u32 *run)
{
    u32 left;
    if (off >= f->size || (f->kind == 1 && (!r->bsize || !r->nindir)) || (f->kind == 2 && !r->hfsAbSize)) return E_UNEXPECTED;
    left = f->size - off;
    if (f->kind == 1) {
        u32 lbn = off / r->bsize, within = off % r->bsize, frag, n = r->nindir;
        int err = E_OK;
        if (lbn < 12) frag = f->db[lbn];
        else if (lbn - 12 < n) err = ufs_indirect(r, 0, f->ib[0], lbn - 12, &frag);
        else if ((lbn - 12 - n) / n < n) {
            u32 k = lbn - 12 - n, mid;
            err = ufs_indirect(r, 1, f->ib[1], k / n, &mid);
            if (!err) err = ufs_indirect(r, 0, mid, k % n, &frag);
        } else return E_UNEXPECTED;                          /* triple indirect: not needed here */
        if (err) return err;
        if (frag == 0 || frag >= r->fsFrags) return E_UNEXPECTED;
        *disk = r->ufsBase + (u64)frag * r->fsize + within;
        *run = r->bsize - within;
    } else if (f->kind == 2) {
        u32 ab = off / r->hfsAbSize, within = off % r->hfsAbSize, i;
        for (i = 0; i < 3; i++) {
            u32 st = f->ext[i][0], cnt = f->ext[i][1];
            if (ab < cnt) {
                if (st + cnt > r->hfsAbCount) return E_UNEXPECTED;
                *disk = r->hfsAlloc + (u64)(st + ab) * r->hfsAbSize + within;
                *run = (cnt - ab) * r->hfsAbSize - within;
                break;
            }
            ab -= cnt;
        }
        if (i == 3) return E_UNEXPECTED;                     /* beyond the three extents */
    } else return E_UNEXPECTED;
    if (*run > left) *run = left;
    return E_OK;
}

/* Longest contiguous disk run starting at file offset off, up to max bytes. */
static int rfile_run(Rhap *r, const RFile *f, u32 off, u32 max, u64 *disk, u32 *len)
{
    u64 d0, d1; u32 run, run1;
    int err = rfile_map(r, f, off, &d0, &run);
    if (err) return err;
    while (run < max && off + run < f->size) {
        if (rfile_map(r, f, off + run, &d1, &run1) || d1 != d0 + run) break;
        run += run1;
    }
    *disk = d0;
    *len = run < max ? run : max;
    return E_OK;
}

int rfile_read(Rhap *r, const RFile *f, u32 off, u32 len, u8 *out)
{
    if (len > f->size || off > f->size - len) return E_UNEXPECTED;
    while (len) {
        u64 disk; u32 n;
        int err = rfile_run(r, f, off, len, &disk, &n);
        if (err) return err;
        if (disk_read_range(r->d, disk, n, out)) return E_IO;
        out += n; off += n; len -= n;
    }
    return E_OK;
}

/* Maps the whole range first, so nothing is written unless all of it can be located. */
int rfile_write(Rhap *r, const RFile *f, u32 off, u32 len, const u8 *data)
{
    u32 o, l;
    if (len > f->size || off > f->size - len) return E_UNEXPECTED;
    for (o = off, l = len; l; ) {
        u64 disk; u32 n;
        int err = rfile_run(r, f, o, l, &disk, &n);
        if (err) return err;
        o += n; l -= n;
    }
    while (len) {
        u64 disk; u32 n;
        int err = rfile_run(r, f, off, len, &disk, &n);
        if (err) return err;
        err = disk_write_range(r->d, disk, n, data);
        if (err) return err;
        data += n; off += n; len -= n;
    }
    return E_OK;
}

int rfile_extents(Rhap *r, const RFile *f, u32 *count)
{
    u32 off = 0, n = 0;
    while (off < f->size) {
        u64 disk; u32 len;
        int err = rfile_run(r, f, off, f->size - off, &disk, &len);
        if (err) return err;
        off += len; n++;
    }
    *count = n;
    return E_OK;
}

/* ---------- UFS ---------- */

static u8 gSec[1024];

static int ufs_inode(Rhap *r, u32 ino, RFile *f, u32 *mode)
{
    u32 cg, cgbase, frag, i;
    u64 off;
    const u8 *p = gSec;
    if (!r->ipg || !r->inopb || !r->fsize || ino < 2 || ino >= r->ncg * r->ipg) return E_UNEXPECTED;   /* also: no UFS opened */
    cg = ino / r->ipg;
    cgbase = r->fpg * cg + r->cgoffset * (cg & ~r->cgmask);
    frag = cgbase + r->iblkno + ((ino % r->ipg) / r->inopb) * (r->bsize / r->fsize);
    if (frag >= r->fsFrags) return E_UNEXPECTED;
    off = r->ufsBase + (u64)frag * r->fsize + (ino % r->inopb) * 128U;
    if (disk_read_range(r->d, off, 128, gSec)) return E_IO;
    *mode = be16(p);
    if (be32(p + 8) != 0 || be32(p + 12) >= 0x80000000U) return E_UNEXPECTED;   /* 64-bit size */
    memset(f, 0, sizeof(*f));
    f->kind = 1;
    f->ino = ino;
    f->size = be32(p + 12);
    for (i = 0; i < 12; i++) f->db[i] = be32(p + 40 + 4 * i);
    for (i = 0; i < 3; i++)  f->ib[i] = be32(p + 88 + 4 * i);
    return E_OK;
}

#define S_IFMT  0170000U
#define S_IFDIR 0040000U
#define S_IFREG 0100000U

/* Looks name up in directory dir; *ino = 0 if it is not there. */
static int ufs_dir_find(Rhap *r, const RFile *dir, const char *name, u32 nlen, u32 *ino)
{
    /* Directory blocks are 1024 bytes on Rhapsody (512 on other FFS); entries never cross one. */
    u32 off, blk = dir->size % 1024 ? 512 : 1024;
    *ino = 0;
    if (dir->size % 512 || !dir->size) return E_UNEXPECTED;
    for (off = 0; off < dir->size; off += blk) {
        u32 o = 0;
        int err = rfile_read(r, dir, off, blk, gSec);
        if (err) return err;
        while (o < blk) {
            u32 di = be32(gSec + o), reclen = be16(gSec + o + 4), namlen = gSec[o + 7];
            if (reclen < 8 || reclen % 4 || o + reclen > blk || namlen + 8 > reclen) return E_UNEXPECTED;
            if (di && namlen == nlen && memcmp(gSec + o + 8, name, nlen) == 0) { *ino = di; return E_OK; }
            o += reclen;
        }
    }
    return E_OK;
}

static char gWhy[120];

int rhap_lookup(Rhap *r, const char *path, RFile *f, u32 *modeOut)
{
    u32 ino = 2, mode;
    int err = ufs_inode(r, ino, f, &mode);
    const char *p = path;
    if (err) { sprintf(gWhy, "root directory unreadable"); return err; }
    while (*p) {
        const char *e;
        if (*p == '/') { p++; continue; }
        for (e = p; *e && *e != '/'; e++) ;
        if ((mode & S_IFMT) != S_IFDIR) { sprintf(gWhy, "%.60s: a path component is not a directory", path); return E_UNEXPECTED; }
        err = ufs_dir_find(r, f, p, (u32)(e - p), &ino);
        if (err) { sprintf(gWhy, "%.60s: damaged directory", path); return err; }
        if (!ino) { sprintf(gWhy, "%.60s: not found", path); return E_UNEXPECTED; }
        err = ufs_inode(r, ino, f, &mode);
        if (err) { sprintf(gWhy, "%.60s: damaged inode %lu", path, (unsigned long)ino); return err; }
        p = e;
    }
    if (modeOut) *modeOut = mode;
    else if ((mode & S_IFMT) != S_IFREG) { sprintf(gWhy, "%.60s: not a regular file", path); return E_UNEXPECTED; }
    return E_OK;
}

/* NeXT disk label at the start of the UFS partition, then the superblock. */
static int ufs_open(Rhap *r)
{
    u8 *l = gSec;
    const u8 *s = gSec;
    u32 secsize, front;
    u64 part = (u64)r->ufsStart * 512, rel, base;
    if (disk_read_range(r->d, part, 512, l)) return E_IO;
    if (memcmp(l, "dlV3", 4) && memcmp(l, "dlV2", 4) && memcmp(l, "NeXT", 4)) {
        sprintf(r->msg, "no NeXT disk label at the start of the Apple_Rhapsody_UFS partition");
        return E_UNEXPECTED;
    }
    secsize = be32(l + 92); front = be16(l + 112);
    if (secsize != 512 && secsize != 1024 && secsize != 2048 && secsize != 4096) {
        sprintf(r->msg, "NeXT disk label: unexpected sector size %lu", (unsigned long)secsize);
        return E_UNEXPECTED;
    }
    /* The label sits at the start of the partition, and the file system starts after the
     * label's front porch: dl_front sectors of dl_secsize bytes. (The label's p_base and
     * dl_label_blkno record the partition's own position when the label was written, in
     * label sectors and device blocks: 9312 x 1024 and 18624 x 512 on a hard disk, 49531 x
     * 2048 twice on the installer CD; they are not needed and not trusted.) The superblock
     * must be found there. */
    rel = (u64)front * secsize;
    base = part + rel;
    if (rel + 8192 + 2048 > (u64)r->ufsBlocks * 512) {
        sprintf(r->msg, "NeXT disk label puts the file system outside its partition");
        return E_UNEXPECTED;
    }
    if (disk_read_range(r->d, base + 8192 + 1024, 512, gSec)) return E_IO;  /* superblock bytes 1024..1535 */
    if (be32(s + 1372 - 1024) != 0x011954U) {
        sprintf(r->msg, "no UFS superblock where the NeXT disk label puts the file system");
        return E_UNEXPECTED;
    }
    if (disk_read_range(r->d, base + 8192, 512, gSec)) return E_IO;          /* bytes 0..511 */
    {
        r->ufsBase  = base;
        r->iblkno   = be32(s + 16); r->cgoffset = be32(s + 24); r->cgmask = be32(s + 28);
        r->fsFrags  = be32(s + 36); r->ncg      = be32(s + 44); r->bsize  = be32(s + 48);
        r->fsize    = be32(s + 52); r->nindir   = be32(s + 116); r->inopb = be32(s + 120);
        r->ipg      = be32(s + 184); r->fpg     = be32(s + 188);
        if ((r->bsize != 4096 && r->bsize != 8192 && r->bsize != 16384) || r->fsize < 512 ||
            r->bsize % r->fsize || r->bsize / r->fsize > 8 || r->nindir != r->bsize / 4 ||
            r->inopb != r->bsize / 128 || !r->ipg || !r->fpg || !r->ncg || !r->fsFrags ||
            rel + (u64)r->fsFrags * r->fsize > (u64)r->ufsBlocks * 512) {
            sprintf(r->msg, "UFS superblock has unsupported or inconsistent values");
            return E_UNEXPECTED;
        }
        gIndKey[0] = gIndKey[1] = ~0ULL;
        return E_OK;
    }
}

/* ---------- HFS (booter partition) ---------- */

static int hfs_find_bootx(Rhap *r)
{
    static u8 node[512];
    u8 *m = gSec;
    u64 part = (u64)r->bootStart * 512;
    RFile cat;
    u32 blessed, nodes, n, guard, i, found = 0;
    if (disk_read_range(r->d, part + 1024, 512, m)) return E_IO;
    if (be16(m) != 0x4244) { sprintf(gWhy, "Apple_Boot partition is not an HFS volume"); return E_UNEXPECTED; }
    if (be16(m + 124) == 0x482B) { sprintf(gWhy, "Apple_Boot partition holds an embedded HFS+ volume"); return E_UNEXPECTED; }
    r->hfsAbCount = be16(m + 18);
    r->hfsAbSize  = be32(m + 20);
    r->hfsAlloc   = part + (u64)be16(m + 28) * 512;
    blessed = be32(m + 92);
    if (!r->hfsAbSize || r->hfsAbSize % 512 ||
        (u64)be16(m + 28) * 512 + (u64)r->hfsAbCount * r->hfsAbSize > (u64)r->bootBlocks * 512) {
        sprintf(gWhy, "HFS volume header inconsistent with the partition"); return E_UNEXPECTED;
    }
    if (!blessed) { sprintf(gWhy, "HFS volume has no blessed folder"); return E_UNEXPECTED; }
    memset(&cat, 0, sizeof(cat));
    cat.kind = 2; cat.size = be32(m + 146);
    for (i = 0; i < 3; i++) { cat.ext[i][0] = be16(m + 150 + 4 * i); cat.ext[i][1] = be16(m + 152 + 4 * i); }
    if (cat.ext[0][1] * r->hfsAbSize + cat.ext[1][1] * r->hfsAbSize + cat.ext[2][1] * r->hfsAbSize < cat.size) {
        sprintf(gWhy, "HFS catalog extends into the extents overflow file"); return E_UNEXPECTED;
    }
    if (rfile_read(r, &cat, 0, 512, node)) { sprintf(gWhy, "HFS catalog unreadable"); return E_UNEXPECTED; }
    if (be16(node + 14 + 18) != 512) { sprintf(gWhy, "HFS catalog node size is not 512"); return E_UNEXPECTED; }
    nodes = cat.size / 512;
    n = be32(node + 14 + 10);                       /* first leaf node */
    for (guard = 0; n && guard < nodes; guard++) {
        u32 nrec, k;
        if (n >= nodes || rfile_read(r, &cat, n * 512, 512, node) || node[8] != 0xFF) {
            sprintf(gWhy, "HFS catalog damaged"); return E_UNEXPECTED;
        }
        nrec = be16(node + 10);
        for (k = 0; k < nrec && k < 250; k++) {
            u32 o = be16(node + 510 - 2 * k), kl, d;
            if (o < 14 || o >= 500) { sprintf(gWhy, "HFS catalog damaged"); return E_UNEXPECTED; }
            kl = node[o];
            d = o + 1 + kl; if (d & 1) d++;
            if (d + 102 > 512 || node[d] != 2) continue;               /* not a file record */
            if (be32(node + o + 2) != blessed || memcmp(node + d + 4, "tbxi", 4)) continue;
            if (found++) { sprintf(gWhy, "more than one file of type 'tbxi' in the blessed folder"); return E_UNEXPECTED; }
            memset(&r->bootx, 0, sizeof(r->bootx));
            r->bootx.kind = 2;
            r->bootx.ino  = be32(node + d + 20);
            r->bootx.size = be32(node + d + 26);
            for (i = 0; i < 3; i++) { r->bootx.ext[i][0] = be16(node + d + 74 + 4 * i); r->bootx.ext[i][1] = be16(node + d + 76 + 4 * i); }
        }
        n = be32(node);
    }
    if (!found) { sprintf(gWhy, "no file of type 'tbxi' (BootX) in the blessed folder"); return E_UNEXPECTED; }
    if ((r->bootx.ext[0][1] + r->bootx.ext[1][1] + r->bootx.ext[2][1]) * r->hfsAbSize < r->bootx.size) {
        sprintf(gWhy, "BootX extends into the extents overflow file"); return E_UNEXPECTED;
    }
    if (r->bootx.size < BOOTX_HEADER_SIZE + 2) { sprintf(gWhy, "BootX is too small"); return E_UNEXPECTED; }
    return E_OK;
}

/* ---------- partition map and the whole picture ---------- */

/* Apple_HFS partitions seen in the map: candidates for the booter when there is no Apple_Boot. */
#define MAX_HFS 16
static u32 gHfs[MAX_HFS][2], gNHfs;

static int find_partitions(Rhap *r)
{
    u8 *b = gSec;
    u32 n, count = 1, nBoot = 0, nUfs = 0;
    gNHfs = 0;
    if (disk_read_range(r->d, 0, 512, b)) return E_IO;
    if (b[0] != 'E' || b[1] != 'R') { sprintf(r->msg, "no Apple partition map on this disk"); return E_UNEXPECTED; }
    /* Hard disks have 512-byte device blocks, CDs 2048 (the installer CD); partition map
     * entries are 512 bytes and count in 512-byte blocks either way. */
    if (be16(b + 2) != 512 && be16(b + 2) != 2048) { sprintf(r->msg, "unexpected device block size in the partition map"); return E_UNEXPECTED; }
    for (n = 1; n <= count && n < 256; n++) {
        if (disk_read_range(r->d, (u64)n * 512, 512, b)) return E_IO;
        if (b[0] != 'P' || b[1] != 'M') break;
        if (n == 1) count = be32(b + 4);
        if (strncmp((const char *)b + 48, "Apple_Boot", 32) == 0) {
            nBoot++; r->bootStart = be32(b + 8); r->bootBlocks = be32(b + 12);
        } else if (strncmp((const char *)b + 48, "Apple_Rhapsody_UFS", 32) == 0) {
            nUfs++; r->ufsStart = be32(b + 8); r->ufsBlocks = be32(b + 12);
        } else if (strncmp((const char *)b + 48, "Apple_HFS", 32) == 0 && gNHfs < MAX_HFS) {
            gHfs[gNHfs][0] = be32(b + 8); gHfs[gNHfs][1] = be32(b + 12); gNHfs++;
        }
    }
    if (nUfs != 1 || nBoot > 1) {
        if (!nUfs)         sprintf(r->msg, "no Apple_Rhapsody_UFS partition");
        else if (nUfs > 1) sprintf(r->msg, "%lu Apple_Rhapsody_UFS partitions; only a disk with one Rhapsody system is handled", (unsigned long)nUfs);
        else               sprintf(r->msg, "%lu Apple_Boot partitions; only a disk with one Rhapsody booter is handled", (unsigned long)nBoot);
        return E_UNEXPECTED;
    }
    if (!nBoot) r->bootStart = r->bootBlocks = 0;      /* look for an HFS booter later */
    /* 28-bit LBA (the Mac OS 9 app's ATA commands) reaches the first 2^28 sectors (128 GB). */
    if (r->ufsStart + r->ufsBlocks > 0x10000000U || r->ufsStart + r->ufsBlocks < r->ufsStart) {
        sprintf(r->msg, "the Rhapsody partition extends beyond 128 GB (28-bit LBA)");
        return E_UNEXPECTED;
    }
    if (r->ufsStart < 64) { sprintf(r->msg, "the Rhapsody partition overlaps the partition map area"); return E_UNEXPECTED; }
    return E_OK;
}

static int booter_ok(Rhap *r)
{
    if (r->bootStart + r->bootBlocks > 0x10000000U || r->bootStart + r->bootBlocks < r->bootStart) {
        sprintf(gWhy, "booter partition extends beyond 128 GB (28-bit LBA)"); return E_UNEXPECTED;
    }
    if (r->bootStart < 64) { sprintf(gWhy, "booter partition overlaps the partition map area"); return E_UNEXPECTED; }
    return hfs_find_bootx(r);
}

/*
 * The booter: the Apple_Boot partition if there is one (hard disks). Without one (the
 * installer CD, where the booter is typed Apple_HFS), every Apple_HFS partition is
 * examined and exactly one must hold, in its blessed folder, a file of type 'tbxi' whose
 * first 10429 bytes are a BootX header this app knows (Apple's original, or
 * the patched v4, v3, v2 or v1), followed by the XCOFF magic. A Mac OS volume's 'tbxi' file
 * (Mac OS ROM) does not qualify, and nothing is guessed if two would.
 */
int bootx_recognised(Rhap *r);    /* core.c */
static int find_booter(Rhap *r)
{
    u32 i, nFound = 0, start = 0, blocks = 0;
    if (r->bootBlocks) return booter_ok(r);
    for (i = 0; i < gNHfs; i++) {
        r->bootStart = gHfs[i][0]; r->bootBlocks = gHfs[i][1];
        if (booter_ok(r) == E_OK && bootx_recognised(r)) { nFound++; start = r->bootStart; blocks = r->bootBlocks; }
    }
    r->bootStart = start; r->bootBlocks = blocks;
    if (nFound != 1) {
        memset(&r->bootx, 0, sizeof(r->bootx));
        if (nFound) sprintf(gWhy, "%lu HFS partitions hold a recognised BootX; not guessing", (unsigned long)nFound);
        else sprintf(gWhy, "no Apple_Boot partition, and no HFS partition with a recognised BootX");
        return E_UNEXPECTED;
    }
    return booter_ok(r);                           /* again, to leave its values in r */
}

int kernel_identify(Rhap *r);    /* core.c */

int rhap_locate(Rhap *r, Disk *d)
{
    int err, i, hadBoot;
    u32 ext = 0, run;
    u64 at = 0;
    memset(r, 0, sizeof(*r));
    r->d = d;
    for (i = 0; i < RHAP_NINFO; i++) r->info[i][0] = 0;
    err = find_partitions(r);
    if (!err) err = ufs_open(r);
    if (err) { if (err == E_IO && !r->msg[0]) sprintf(r->msg, "disk read error"); return err; }

    /* booter first: a disk without any is refused */
    gWhy[0] = 0;
    hadBoot = r->bootBlocks != 0;
    r->bootxErr = find_booter(r);
    if (r->bootxErr && !hadBoot) { sprintf(r->msg, "%.150s", gWhy); return E_UNEXPECTED; }
    if (!r->bootxErr && (rfile_extents(r, &r->bootx, &ext) || rfile_map(r, &r->bootx, 0, &at, &run))) {
        r->bootxErr = E_UNEXPECTED; sprintf(gWhy, "BootX's extents lie outside the HFS volume");
    }
    if (!r->bootxErr)
        sprintf(r->info[4], "BootX: HFS file %lu, %lu bytes, %lu extent(s), starts at sector %lu + %lu",
                (unsigned long)r->bootx.ino, (unsigned long)r->bootx.size, (unsigned long)ext,
                (unsigned long)(at >> 9), (unsigned long)(at & 511));
    else sprintf(r->info[4], "BootX: %.100s", gWhy[0] ? gWhy : "unreadable");

    sprintf(r->info[0], "partitions: %s at block %lu (%lu blocks), Apple_Rhapsody_UFS at block %lu (%lu blocks)",
            hadBoot ? "Apple_Boot" : "booter (Apple_HFS)",
            (unsigned long)r->bootStart, (unsigned long)r->bootBlocks, (unsigned long)r->ufsStart, (unsigned long)r->ufsBlocks);
    sprintf(r->info[1], "UFS at partition offset %lu: block %lu, fragment %lu, %lu cylinder groups",
            (unsigned long)(r->ufsBase - (u64)r->ufsStart * 512), (unsigned long)r->bsize,
            (unsigned long)r->fsize, (unsigned long)r->ncg);

    gWhy[0] = 0;
    r->kernelErr = rhap_lookup(r, "/mach_kernel", &r->kernel, NULL);
    if (!r->kernelErr && r->kernel.size != KERNEL_SIZE) { r->kernelErr = E_UNEXPECTED; sprintf(gWhy, "/mach_kernel has an unexpected size"); }
    if (!r->kernelErr) {
        r->kernelErr = kernel_identify(r);
        if (r->kernelErr == E_BADSOURCE) sprintf(gWhy, "/mach_kernel is not the Rhapsody 1.2v3 kernel (checksum)");
        else if (r->kernelErr) sprintf(gWhy, "/mach_kernel: block map damaged or unreadable");
    }
    if (!r->kernelErr && rfile_extents(r, &r->kernel, &ext)) { r->kernelErr = E_UNEXPECTED; sprintf(gWhy, "/mach_kernel: block map unreadable"); }
    if (!r->kernelErr)
        sprintf(r->info[2], "/mach_kernel: inode %lu, %lu bytes, %lu extent(s), identified",
                (unsigned long)r->kernel.ino, (unsigned long)r->kernel.size, (unsigned long)ext);
    else sprintf(r->info[2], "kernel: %.100s", gWhy[0] ? gWhy : "unreadable");

    gWhy[0] = 0;
    r->rageErr = rhap_lookup(r, "/private/Drivers/ppc/IONDRV.config/ATYRage_ndrv", &r->rage, NULL);
    if (!r->rageErr && r->rage.size != RAGE_FILE_SIZE) { r->rageErr = E_UNEXPECTED; sprintf(gWhy, "ATYRage_ndrv has an unexpected size"); }
    if (!r->rageErr && rfile_extents(r, &r->rage, &ext)) { r->rageErr = E_UNEXPECTED; sprintf(gWhy, "ATYRage_ndrv: block map unreadable"); }
    if (!r->rageErr)
        sprintf(r->info[3], "ATYRage_ndrv: inode %lu, %lu bytes, %lu extent(s)",
                (unsigned long)r->rage.ino, (unsigned long)r->rage.size, (unsigned long)ext);
    else sprintf(r->info[3], "Rage driver file: %.100s", gWhy[0] ? gWhy : "unreadable");

    return E_OK;
}

/*
 * Opens an HFS volume that starts at block 0 of disk d and spans blocks 512-byte
 * blocks (for example a booter image file read through a Disk adapter) and locates
 * its BootX like the booter partition's: r becomes usable with the bootx_* functions.
 */
int rhap_open_hfs(Rhap *r, Disk *d, u32 blocks)
{
    memset(r, 0, sizeof(*r));
    r->d = d;
    r->bootStart = 0;
    r->bootBlocks = blocks;
    gWhy[0] = 0;
    r->bootxErr = hfs_find_bootx(r);
    if (r->bootxErr) sprintf(r->msg, "%.150s", gWhy);
    return r->bootxErr;
}
