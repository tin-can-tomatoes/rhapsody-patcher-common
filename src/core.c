#include "core.h"
#include "md5.h"
#include "bootx_additions.h"   /* generated: our Forth words for the BootX header */
#if BOOTX_EMBED_ORIGINAL
#include "bootx_orig.h"        /* generated: Apple's original header, only in builds configured with it */
#endif
#include <stdio.h>
#include <string.h>

static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }

/* ---- kernel patches made of whole instruction or data words in /mach_kernel ----
 * Offsets are within the kernel file; they are mapped to the disk through its block map. */

typedef struct { u32 off; u32 orig; u32 fixed; } WordSite;

/* Clock-speed fix: stops the speed measurement overflowing above about 1.07 GHz. */
static const WordSite kClock[5] = {
    { 2236584U, 0x7D0903D6U, 0x7D090396U },
    { 2236152U, 0x7D4731D6U, 0x60000000U },
    { 2236168U, 0x4C000382U, 0x7D4703D6U },
    { 2236172U, 0x4C000382U, 0x7D4A31D6U },
    { 2236180U, 0x7D4A03D6U, 0x60000000U }
};

/* Monitor timing table: the first entry (512x384 60 Hz) becomes 1920x1080 60 Hz, accepted
 * when the monitor's EDID has that standard timing or the 640x480 60 Hz established timing. */
static const WordSite kMode1080[2] = {
    { 2285972U, 0x00000082U, 0x000001FEU },
    { 2285976U, 0x2140FF00U, 0xD1C00500U }
};

/* NVRAM areas found early: in ppc_init, the call that only prints the machine class
 * becomes a call to InitNVRAMPartitions, so that the kernel knows where the NVRAM
 * partitions are before devices read their saved properties (aimed at the saved
 * screen resolution not being restored on New World machines; untested on hardware). */
static const WordSite kNvram[1] = {
    { 2232204U, 0x48000441U, 0x4BFFF689U }
};

/* MD5 of Apple's /mach_kernel (1.2v3, 2983828 bytes). kernel_identify hashes the whole
 * file with every patch site replaced by its original word, so the result does not
 * depend on which patches are applied; any other difference means another kernel. */
static const char kKernelMd5[] = "fa6895fde763461f1fd678ab2ed2f8de";

static void mask_sites(u8 *buf, u32 off, u32 len, const WordSite *t, int n)
{
    int i, k;
    for (i = 0; i < n; i++)
        for (k = 0; k < 4; k++) {
            u32 o = t[i].off + (u32)k;
            if (o >= off && o < off + len) buf[o - off] = (u8)(t[i].orig >> (24 - 8 * k));
        }
}

int kernel_identify(Rhap *r);
int kernel_identify(Rhap *r)
{
    static u8 buf[16384];
    Md5 m;
    u8 dig[16];
    char hex[33];
    u32 off = 0;
    int i;
    md5_init(&m);
    while (off < r->kernel.size) {
        u32 n = r->kernel.size - off;
        int err;
        if (n > sizeof(buf)) n = sizeof(buf);
        err = rfile_read(r, &r->kernel, off, n, buf);
        if (err) return err;
        mask_sites(buf, off, n, kClock, 5);
        mask_sites(buf, off, n, kMode1080, 2);
        mask_sites(buf, off, n, kNvram, 1);
        md5_update(&m, buf, n);
        off += n;
    }
    md5_final(&m, dig);
    for (i = 0; i < 16; i++) sprintf(hex + 2 * i, "%02x", dig[i]);
    return strcmp(hex, kKernelMd5) == 0 ? E_OK : E_BADSOURCE;     /* E_BADSOURCE: another kernel */
}

static int words_state(Rhap *r, const WordSite *t, int n)
{
    int i, nOrig = 0, nFixed = 0;
    if (r->kernelErr || r->kernel.kind == 0) return ST_UNKNOWN;
    for (i = 0; i < n; i++) {
        u8 w[4]; u32 v;
        int err = rfile_read(r, &r->kernel, t[i].off, 4, w);
        if (err == E_IO) return ST_ERROR;
        if (err) return ST_UNKNOWN;
        v = be32(w);
        if (v == t[i].orig) nOrig++; else if (v == t[i].fixed) nFixed++;
    }
    if (nOrig == n) return ST_ORIGINAL;
    if (nFixed == n) return ST_PATCHED;
    return ST_UNKNOWN;
}

static int words_apply(Rhap *r, const WordSite *t, int n, int undo)
{
    int i, st = words_state(r, t, n);
    if (st == ST_ERROR) return E_IO;
    if (st == ST_UNKNOWN) return E_UNEXPECTED;
    if ((st == ST_PATCHED) != (undo != 0)) return E_OK;      /* already in the wanted state */
    for (i = 0; i < n; i++) {
        u32 v = undo ? t[i].orig : t[i].fixed;
        u8 w[4];
        int err;
        w[0] = (u8)(v >> 24); w[1] = (u8)(v >> 16); w[2] = (u8)(v >> 8); w[3] = (u8)v;
        err = rfile_write(r, &r->kernel, t[i].off, 4, w);     /* may straddle two blocks */
        if (err) return err;
    }
    return words_state(r, t, n) == (undo ? ST_ORIGINAL : ST_PATCHED) ? E_OK : E_VERIFY;
}

int clock_state(Rhap *r)            { return words_state(r, kClock, 5); }
int clock_apply(Rhap *r, int undo)  { return words_apply(r, kClock, 5, undo); }
int mode1080_state(Rhap *r)           { return words_state(r, kMode1080, 2); }
int mode1080_apply(Rhap *r, int undo) { return words_apply(r, kMode1080, 2, undo); }
int nvram_state(Rhap *r)              { return words_state(r, kNvram, 1); }
int nvram_apply(Rhap *r, int undo)    { return words_apply(r, kNvram, 1, undo); }

/* ---- boot loader (BootX) text header ----
 *
 * The patched header (v4) is made at run time, so the app needs no Apple text to
 * apply it: from Apple's original header as read from the disk (bootx_derive), or
 * from an earlier patched header v2 or v3 (bootx_derive_earlier), whose Apple parts
 * are the same. Undo, and updating the first patched header v1, need the original
 * from elsewhere: built in (BOOTX_EMBED_ORIGINAL, only when the build was configured
 * with an extracted original) or the backup the front end saved before applying the
 * patch. Without either, Undo of v4 can put back the v2 or v3 header the front end
 * saved before an update from it ("previous").
 */

#define BOOTX_LEN    BOOTX_HEADER_SIZE
#ifndef BOOTX_EMBED_ORIGINAL
#define BOOTX_EMBED_ORIGINAL 0
#endif
static const char kBootxOrigMd5[] = "2f6ac954858b4d776ac10ca590f456e6";   /* Apple's original */
static const char kBootxNewMd5[]  = "fc29bfff1cb6ea1a0d2007d3a081dbc6";   /* current patched header (v4) */
static const char kBootxV3Md5[]   = "5388633d06639c53083924a33cb071ce";   /* earlier patched header v3 */
static const char kBootxV2Md5[]   = "c4ef4ddecc968378a9622c8b3d304e9f";   /* earlier patched header v2 */
static const char kBootxV1Md5[]   = "658aa46f6ae5fbcf7ab624acfa741cfa";   /* first patched header v1 */
/* In every patched version our additions and padding fill the same region, from just
 * after "<BOOT-SCRIPT>" and its newline to the 272 bytes of Apple's boot script at the end. */
#define BOOTX_TAIL_LEN 272U
static u8 gHeader[BOOTX_LEN];      /* header last read from the disk */
static u8 gOrig[BOOTX_LEN];        /* original from the disk, the build or the backup */
static u8 gNew[BOOTX_LEN];         /* patched header made from it */

static int md5_is(const u8 *b, u32 len, const char *want)
{
    char hex[33];
    md5_hex(b, len, hex);
    return strcmp(hex, want) == 0;
}

/* Index of tag in h, or -1 unless it occurs exactly once. */
static long find_once(const u8 *h, u32 n, const char *tag)
{
    u32 tl = (u32)strlen(tag), i;
    long at = -1;
    for (i = 0; i + tl <= n; i++) {
        if (memcmp(h + i, tag, tl) == 0) {
            if (at >= 0) return -1;
            at = (long)i;
        }
    }
    return at;
}

static u32 escaped_len(u8 c) { return c == '&' ? 5 : (c == '<' || c == '>') ? 4 : 1; }

int bootx_is_original(const u8 *header) { return md5_is(header, BOOTX_LEN, kBootxOrigMd5); }
int bootx_is_v2(const u8 *header)       { return md5_is(header, BOOTX_LEN, kBootxV2Md5); }
int bootx_is_v3(const u8 *header)       { return md5_is(header, BOOTX_LEN, kBootxV3Md5); }
int bootx_earlier_version(const u8 *header)
{
    if (bootx_is_v3(header)) return BOOTX_V_V3;
    if (bootx_is_v2(header)) return BOOTX_V_V2;
    return BOOTX_V_UNKNOWN;
}
int bootx_has_embedded(void)            { return BOOTX_EMBED_ORIGINAL; }

static u32 additions_len(void)
{
    u32 i, n = 0;
    for (i = 0; i < BOOTX_ADD_LEN; i++) n += escaped_len((u8)(kBootxAddX[i] ^ BOOTX_KEY));
    return n;
}

/* Writes our additions (& < > escaped) and the padding into out[0..len): with P padding
 * bytes, P/64 lines of 63 spaces and a newline, preceded by a line of P%64-1 spaces and
 * a newline if P%64 is not zero. */
static int put_additions(u8 *out, u32 len)
{
    u32 i, o = 0, full, rest, add = additions_len();
    if (add > len) return E_BADSOURCE;
    for (i = 0; i < BOOTX_ADD_LEN; i++) {
        u8 c = (u8)(kBootxAddX[i] ^ BOOTX_KEY);
        const char *e = c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : NULL;
        if (e) { memcpy(out + o, e, strlen(e)); o += (u32)strlen(e); }
        else out[o++] = c;
    }
    full = (len - add) / 64; rest = (len - add) % 64;
    if (rest) { memset(out + o, ' ', rest - 1); o += rest - 1; out[o++] = '\n'; }
    for (i = 0; i < full; i++) { memset(out + o, ' ', 63); o += 63; out[o++] = '\n'; }
    return o == len ? E_OK : E_BADSOURCE;
}

/*
 * Makes the patched header from Apple's original (see tools/gen-bootx-data.py
 * for the same edits in Python): " PowerMac3,6" goes at the end of the
 * <COMPATIBLE> list; the <ICON ...> ... </ICON> section is removed; our Forth
 * words and padding go right after "<BOOT-SCRIPT>" and its newline, so that the
 * length stays BOOTX_LEN. The result must have the known MD5.
 */
int bootx_derive(const u8 *orig, u8 *out)
{
    static const char kTagCompat[] = "\n</COMPATIBLE>", kTagIcon[] = "<ICON",
                      kTagIconEnd[] = "</ICON>\n", kTagScript[] = "<BOOT-SCRIPT>\n",
                      kModel[] = " PowerMac3,6";
    long compat, icon, iconEnd, script, head;
    u32 o;
    if (orig == out || !bootx_is_original(orig)) return E_BADSOURCE;
    compat  = find_once(orig, BOOTX_LEN, kTagCompat);
    icon    = find_once(orig, BOOTX_LEN, kTagIcon);
    iconEnd = find_once(orig, BOOTX_LEN, kTagIconEnd);
    script  = find_once(orig, BOOTX_LEN, kTagScript);
    if (compat < 0 || icon < 0 || iconEnd < 0 || script < 0) return E_BADSOURCE;
    iconEnd += (long)strlen(kTagIconEnd);
    script  += (long)strlen(kTagScript);
    if (!(compat < icon && icon < iconEnd && iconEnd <= script)) return E_BADSOURCE;
    if ((u32)script != BOOTX_LEN - BOOTX_TAIL_LEN) return E_BADSOURCE;
    /* head = original up to the list end + model + rest up to the icon + after the icon up to the script */
    head = compat + (long)strlen(kModel) + (icon - compat) + (script - iconEnd);
    o = 0;
    memcpy(out + o, orig, (u32)compat);                        o += (u32)compat;
    memcpy(out + o, kModel, strlen(kModel));                   o += (u32)strlen(kModel);
    memcpy(out + o, orig + compat, (u32)(icon - compat));      o += (u32)(icon - compat);
    memcpy(out + o, orig + iconEnd, (u32)(script - iconEnd));  o += (u32)(script - iconEnd);
    if (o != (u32)head || put_additions(out + o, BOOTX_LEN - BOOTX_TAIL_LEN - o)) return E_BADSOURCE;
    memcpy(out + BOOTX_LEN - BOOTX_TAIL_LEN, orig + script, BOOTX_TAIL_LEN);
    return md5_is(out, BOOTX_LEN, kBootxNewMd5) ? E_OK : E_BADSOURCE;
}

/* Makes the current patched header from an earlier patched header that shares the
 * additions region (v2 or v3) by replacing that region. */
int bootx_derive_earlier(const u8 *old, u8 *out)
{
    long start;
    if (old == out || bootx_earlier_version(old) == BOOTX_V_UNKNOWN) return E_BADSOURCE;
    start = find_once(old, BOOTX_LEN, "<BOOT-SCRIPT>\n");
    if (start < 0) return E_BADSOURCE;
    start += 14;
    memcpy(out, old, BOOTX_LEN);
    if (put_additions(out + start, BOOTX_LEN - BOOTX_TAIL_LEN - (u32)start)) return E_BADSOURCE;
    return md5_is(out, BOOTX_LEN, kBootxNewMd5) ? E_OK : E_BADSOURCE;
}

/* Copies a verified original into gOrig: the built-in one if there is one, else the backup. */
static int bootx_original(const u8 *backup)
{
#if BOOTX_EMBED_ORIGINAL
    u32 i;
    for (i = 0; i < BOOTX_LEN; i++) gOrig[i] = (u8)(kBootxOrigX[i] ^ BOOTX_KEY);
    if (bootx_is_original(gOrig)) return 1;
#endif
    if (backup && bootx_is_original(backup)) { memcpy(gOrig, backup, BOOTX_LEN); return 1; }
    return 0;
}

/* The header is the start of BootX's data fork, located in the HFS booter partition. */
int bootx_read_header(Rhap *r, u8 *out)
{
    if (r->bootxErr || r->bootx.kind == 0) return E_UNEXPECTED;
    return rfile_read(r, &r->bootx, 0, BOOTX_LEN, out);
}

/* 1 if the located BootX starts with a header this app knows, followed by the XCOFF magic. */
int bootx_recognised(Rhap *r);
int bootx_recognised(Rhap *r)
{
    u8 magic[2];
    if (r->bootx.kind == 0 || rfile_read(r, &r->bootx, 0, BOOTX_LEN, gHeader) ||
        rfile_read(r, &r->bootx, BOOTX_LEN, 2, magic) || magic[0] != 0x01 || magic[1] != 0xDF) return 0;
    return md5_is(gHeader, BOOTX_LEN, kBootxOrigMd5) || md5_is(gHeader, BOOTX_LEN, kBootxNewMd5) ||
           md5_is(gHeader, BOOTX_LEN, kBootxV3Md5) || md5_is(gHeader, BOOTX_LEN, kBootxV2Md5) ||
           md5_is(gHeader, BOOTX_LEN, kBootxV1Md5);
}

/* Which header Undo of the current patched header would write. */
int bootx_undo_source(const u8 *backup, const u8 *previous)
{
    if (bootx_original(backup)) return BOOTX_UNDO_ORIGINAL;
    if (previous && bootx_earlier_version(previous) != BOOTX_V_UNKNOWN) return BOOTX_UNDO_PREVIOUS;
    return BOOTX_UNDO_NONE;
}

/* Reads the header into gHeader; returns its version (BOOTX_V_*) or -1 (read error). */
static int bootx_read_version(Rhap *r)
{
    u8 magic[2];
    int err;
    if (r->bootxErr || r->bootx.kind == 0) return BOOTX_V_UNKNOWN;
    err = rfile_read(r, &r->bootx, 0, BOOTX_LEN, gHeader);
    if (!err) err = rfile_read(r, &r->bootx, BOOTX_LEN, 2, magic);
    if (err) return err == E_IO ? -1 : BOOTX_V_UNKNOWN;
    if (magic[0] != 0x01 || magic[1] != 0xDF) return BOOTX_V_UNKNOWN;
    if (md5_is(gHeader, BOOTX_LEN, kBootxOrigMd5)) return BOOTX_V_ORIGINAL;
    if (md5_is(gHeader, BOOTX_LEN, kBootxNewMd5))  return BOOTX_V_CURRENT;
    if (md5_is(gHeader, BOOTX_LEN, kBootxV3Md5))   return BOOTX_V_V3;
    if (md5_is(gHeader, BOOTX_LEN, kBootxV2Md5))   return BOOTX_V_V2;
    if (md5_is(gHeader, BOOTX_LEN, kBootxV1Md5))   return BOOTX_V_V1;
    return BOOTX_V_UNKNOWN;
}

int bootx_version(Rhap *r)
{
    int v = bootx_read_version(r);
    return v < 0 ? BOOTX_V_UNKNOWN : v;
}

int bootx_state(Rhap *r, const u8 *backup)
{
    switch (bootx_read_version(r)) {
        case -1:               return ST_ERROR;
        case BOOTX_V_ORIGINAL: return ST_ORIGINAL;
        case BOOTX_V_CURRENT:  return ST_PATCHED;
        case BOOTX_V_V3:                                     /* updatable in every build */
        case BOOTX_V_V2:       return ST_OLDPATCH;
        case BOOTX_V_V1:       return bootx_original(backup) ? ST_OLDPATCH : ST_OLDPATCH_STUCK;
        default:               return ST_UNKNOWN;
    }
}

/*
 * Apply (or update) writes the current patched header, made from the original on the
 * disk, from v2 or v3 on the disk, or (v1) from the built-in or backup original. Undo
 * writes the original (built in or backup); without one, Undo of the current header
 * writes the saved previous v2 or v3 header (previous, checked by MD5). The header on the disk is
 * recognised by MD5 before anything is written and checked again afterwards.
 */
int bootx_apply(Rhap *r, int undo, const u8 *backup, const u8 *previous)
{
    const u8 *data;
    int v = bootx_read_version(r), err, want;
    if (v < 0) return E_IO;
    if (v == BOOTX_V_UNKNOWN) return E_UNEXPECTED;
    want = undo ? BOOTX_V_ORIGINAL : BOOTX_V_CURRENT;
    if (v == want) return E_OK;
    if (undo) {
        if (bootx_original(backup)) data = gOrig;
        else if (v == BOOTX_V_CURRENT && previous && bootx_earlier_version(previous) != BOOTX_V_UNKNOWN) {
            memcpy(gNew, previous, BOOTX_LEN); data = gNew; want = bootx_earlier_version(previous);
        } else return E_NOBACKUP;
    } else {
        if (v == BOOTX_V_ORIGINAL)  err = bootx_derive(gHeader, gNew);      /* the disk's own original */
        else if (v == BOOTX_V_V2 || v == BOOTX_V_V3) err = bootx_derive_earlier(gHeader, gNew);
        else if (bootx_original(backup)) err = bootx_derive(gOrig, gNew);   /* v1 */
        else return E_NOBACKUP;
        if (err) return err;
        data = gNew;
    }
    err = rfile_write(r, &r->bootx, 0, BOOTX_LEN, data);
    if (err) return err;
    return bootx_read_version(r) == want ? E_OK : E_VERIFY;
}

/* ---- Rage 128 driver: contents of /private/Drivers/ppc/IONDRV.config/ATYRage_ndrv ---- */

static const char kRageOrigMd5[]   = "3079ccec2a616e5fb625c1cd9eff48d4";   /* original ATYRage_ndrv */
static const char kRageInstMd5[]   = "ded3c71b249a4ec627f6bd1d349c979c";   /* current driver (v3), zero padded */
static const char kRageInst2Md5[]  = "670a9de0722095a8f954d4841d284b1c";   /* earlier driver v2 (keeps the saved mode check) */
static const char kRageInst1Md5[]  = "7a2128ad5eaae2a2354c476e43132683";   /* earlier driver v1 (lower version) */
static const char kRageDriverMd5[] = "a3d408330b326ef32a4e2e71662e52e0";   /* prepared driver, 62783 bytes */

int rage_read_file(Rhap *r, u8 *out)
{
    if (r->rageErr || r->rage.kind == 0) return E_UNEXPECTED;
    return rfile_read(r, &r->rage, 0, RAGE_FILE_SIZE, out);
}

static int rage_write_file(Rhap *r, const u8 *in)
{
    return rfile_write(r, &r->rage, 0, RAGE_FILE_SIZE, in);
}

static u8 gRage[RAGE_FILE_SIZE];

int rage_state(Rhap *r)
{
    char hex[33];
    int err = rage_read_file(r, gRage);
    if (err) return err == E_IO ? ST_ERROR : ST_UNKNOWN;
    md5_hex(gRage, RAGE_FILE_SIZE, hex);
    if (strcmp(hex, kRageOrigMd5) == 0) return ST_ORIGINAL;
    if (strcmp(hex, kRageInstMd5) == 0) return ST_PATCHED;
    if (strcmp(hex, kRageInst2Md5) == 0 || strcmp(hex, kRageInst1Md5) == 0) return ST_OLDPATCH;
    return ST_UNKNOWN;
}

int rage_is_original(const u8 *file)
{
    char hex[33];
    md5_hex(file, RAGE_FILE_SIZE, hex);
    return strcmp(hex, kRageOrigMd5) == 0;
}

/* Offsets inside the 62783-byte driver: version byte, then the eight timing bytes. */
#define RAGE_VERSION_OFFSET 55745U

/* Two branches in the driver's init code become unconditional, so that it keeps
 * the saved display mode (driver v3; untested on hardware). */
static const WordSite kRageWord[2] = {
    { 0x1358U, 0x41820044U, 0x48000044U },
    { 0x1380U, 0x4182001CU, 0x4800001CU }
};

int rage_prepare(u8 *driver)
{
    char hex[33];
    int i;
    for (i = 0; i < ATI_NSITES; i++) {
        u32 o = kAtiSiteOffset[i] - ATI_DRIVER_OFFSET;
        if (driver[o] != kAtiSiteOrig[i] && driver[o] != kAtiSiteNew[i]) return E_BADSOURCE;
        driver[o] = kAtiSiteNew[i];              /* standard 1920x1080 timing */
    }
    if (driver[RAGE_VERSION_OFFSET] != 0x01 && driver[RAGE_VERSION_OFFSET] != 0x09) return E_BADSOURCE;
    driver[RAGE_VERSION_OFFSET] = 0x09;          /* outrank the driver in the card's ROM */
    for (i = 0; i < 2; i++) {
        u8 *w = driver + kRageWord[i].off;
        u32 v = be32(w), f = kRageWord[i].fixed;
        if (v != kRageWord[i].orig && v != f) return E_BADSOURCE;
        w[0] = (u8)(f >> 24); w[1] = (u8)(f >> 16); w[2] = (u8)(f >> 8); w[3] = (u8)f;
    }
    md5_hex(driver, RAGE_DRIVER_SIZE, hex);
    return strcmp(hex, kRageDriverMd5) == 0 ? E_OK : E_BADSOURCE;
}

int rage_install(Rhap *r, const u8 *driver)
{
    char hex[33];
    int st = rage_state(r), err;
    if (st == ST_ERROR) return E_IO;
    if (st == ST_UNKNOWN) return E_UNEXPECTED;
    if (st == ST_PATCHED) return E_OK;
    md5_hex(driver, RAGE_DRIVER_SIZE, hex);
    if (strcmp(hex, kRageDriverMd5) != 0) return E_BADSOURCE;
    memcpy(gRage, driver, RAGE_DRIVER_SIZE);
    memset(gRage + RAGE_DRIVER_SIZE, 0, RAGE_FILE_SIZE - RAGE_DRIVER_SIZE);
    err = rage_write_file(r, gRage);
    if (err) return err;
    return rage_state(r) == ST_PATCHED ? E_OK : E_VERIFY;
}

int rage_restore(Rhap *r, const u8 *origFile)
{
    int st = rage_state(r), err;
    if (st == ST_ERROR) return E_IO;
    if (st == ST_UNKNOWN) return E_UNEXPECTED;
    if (st == ST_ORIGINAL) return E_OK;
    if (!rage_is_original(origFile)) return E_NOBACKUP;
    err = rage_write_file(r, origFile);
    if (err) return err;
    return rage_state(r) == ST_ORIGINAL ? E_OK : E_VERIFY;
}

/* ---- Mac OS 9 "ATI Driver Update": 1920x1080 timing ---- */

const u32 kAtiSiteOffset[ATI_NSITES] = { 1230748U, 1230749U, 1230752U, 1230753U, 1230756U, 1230759U, 1230766U, 1230769U };
const u8  kAtiSiteOrig[ATI_NSITES]   = { 0x3e, 0x70, 0x09, 0x40, 0x20, 0x90, 0x03, 0x03 };
const u8  kAtiSiteNew[ATI_NSITES]    = { 0x3a, 0x02, 0x08, 0x98, 0x58, 0x2c, 0x04, 0x05 };

/* The same timing entry sits in each of the four Rage 128 drivers in the file. */
const AtiDriver kAtiDriver[ATI_NDRIVERS] = {
    { "ATY,Rage128y",  1230748U },
    { "ATY,Rage128s",  1167899U },
    { "ATY,Rage128Ps", 1098881U },
    { "ATY,Rage128Pd", 1466048U }
};

u32 ati_site_offset(int driver, int site)
{
    return kAtiDriver[driver].firstSite + (kAtiSiteOffset[site] - kAtiSiteOffset[0]);
}

int ati_state(const u8 bytes[ATI_NSITES])
{
    int i, nOrig = 0, nNew = 0;
    for (i = 0; i < ATI_NSITES; i++) {
        if (bytes[i] == kAtiSiteOrig[i]) nOrig++;
        if (bytes[i] == kAtiSiteNew[i]) nNew++;
    }
    if (nNew == ATI_NSITES) return ST_PATCHED;
    if (nOrig == ATI_NSITES) return ST_ORIGINAL;
    return ST_UNKNOWN;
}

const char *state_name(int st)
{
    switch (st) {
        case ST_ORIGINAL: return "not applied";
        case ST_PATCHED:  return "applied";
        case ST_OLDPATCH: return "earlier version applied";
        case ST_OLDPATCH_STUCK: return "earlier version applied; this build cannot update it";
        case ST_ERROR:    return "read error";
        default:          return "unrecognised";
    }
}

const char *error_name(int err)
{
    switch (err) {
        case E_OK:         return "done";
        case E_IO:         return "disk read or write error";
        case E_UNEXPECTED: return "disk contents not recognised; nothing written";
        case E_VERIFY:     return "read-back did not match";
        case E_NOBACKUP:   return "no valid backup of the original";
        case E_BADSOURCE:  return "source data not as expected; nothing written";
        default:           return "unknown error";
    }
}
