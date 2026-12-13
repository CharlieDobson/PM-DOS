/*
 * FIND.C - the directory search, and whether a drive is there, for XARC
 * (DIRS.C, and PMDOSPLT.C's PlatFindFirst for the archive code) and for
 * TREEVIEW (SCAN.C), which links this object from CMD\XARC.
 *
 * LONG NAMES.  714Eh, 714Fh and 71A1h when the kernel has its long-name
 * calls switched on, and the classic 4Eh and 4Fh when CONFIG.SYS has
 * LFN=OFF - for good, once 714Eh has said the calls are not there.  The
 * classic search keeps its place in the DTA, so the DTA is pointed at
 * this search's own record before every call, and two searches can be
 * open at once.
 *
 * THE SIZE IS 64 BITS: the 71h record carries the high half at +1Ch and
 * the low half at +20h; the classic record has only the low half.
 *
 * NO VOLUME LABEL unless the mask asks for one: the classic search can
 * hand the label back whatever the mask says, and it is passed over.
 *
 * A SEARCH THAT MET A CRITICAL ERROR HAS FAILED, whatever came back.  The
 * handler (DOSINT.ASM) fails the call and counts it, and a search is
 * more than one read: find_first and find_next look at the count before
 * and after, as the toolkit's DfFindFirst did, and the caller asks the
 * question (crit_ask, UI.C) and tries again.  The count moves only while
 * the screen's handler is installed (crit_install).
 */
#include "xsys.h"
#include <string.h>

#define ATTR_LABEL  0x08

static void find_fill( FIND *fd )
{
    uint32_t stamp;

    if ( fd->lfn ) {
        strncpy( fd->name, (const char *)fd->rec + 0x2C, sizeof( fd->name ) - 1 );
        fd->attr = (uint8_t)RD32( fd->rec );
        stamp = RD32( fd->rec + 0x14 );             /* date high, time low */
        fd->size = xa_make64( RD32( fd->rec + 0x1C ), RD32( fd->rec + 0x20 ) );
    } else {
        strncpy( fd->name, (const char *)fd->rec + 0x1E, 13 );
        fd->attr = fd->rec[0x15];
        stamp = ((uint32_t)RD16( fd->rec + 0x18 ) << 16) | RD16( fd->rec + 0x16 );
        fd->size = xa_make64( 0, RD32( fd->rec + 0x1A ) );
    }
    fd->name[sizeof( fd->name ) - 1] = 0;
    fd->date = (uint16_t)(stamp >> 16);
    fd->time = (uint16_t)(stamp & 0xFFFF);
}

/* 4Eh ("pattern" given) or 4Fh, with this search's record as the DTA */
static int classic_find( FIND *fd, const char *pattern )
{
    REGS regs;

    xa_clear( &regs );
    regs.edx = (uint32_t)fd->rec;
    xa_dos( &regs, 0x1A00 );
    xa_clear( &regs );
    if ( pattern ) {
        regs.edx = (uint32_t)pattern;
        regs.ecx = (uint32_t)fd->attrs;
        return xa_dos( &regs, 0x4E00 );
    }
    return xa_dos( &regs, 0x4F00 );
}

/* the classic search's next entry that is not a label nobody asked for */
static int classic_next( FIND *fd, int rc )
{
    while ( rc == 0 && (fd->rec[0x15] & ATTR_LABEL) && !(fd->attrs & ATTR_LABEL) ) {
        rc = classic_find( fd, NULL );
    }
    return rc;
}

void find_close( FIND *fd )
{
    REGS regs;

    if ( fd->lfn && fd->handle != 0xFFFFFFFFUL ) {
        xa_clear( &regs );
        regs.ebx = fd->handle;
        xa_dos( &regs, 0x71A1 );
    }
    fd->handle = 0xFFFFFFFFUL;
}

int find_first( const char *pattern, int attrs, FIND *fd )
{
    REGS regs;
    uint32_t before = crit_hits;
    int rc = -1;

    fd->lfn = 0;
    fd->handle = 0xFFFFFFFFUL;
    fd->attrs = attrs;
    if ( xa_lfn ) {
        xa_clear( &regs );
        regs.edx = (uint32_t)pattern;
        regs.edi = (uint32_t)fd->rec;
        regs.ecx = (uint32_t)attrs;
        regs.esi = 1;                           /* DOS date and time */
        regs.flags = 1;
        rc = xa_dos( &regs, 0x714E );
        if ( rc == 0x7100 ) {
            xa_lfn = 0;
            rc = -1;
        } else if ( rc == 0 ) {
            fd->lfn = 1;
            fd->handle = AX( regs );
        }
    }
    if ( rc < 0 ) {
        rc = classic_next( fd, classic_find( fd, pattern ) );
    }
    if ( crit_hits != before ) {
        find_close( fd );
        return 1;
    }
    if ( rc ) {
        return 1;
    }
    find_fill( fd );
    return 0;
}

int find_next( FIND *fd )
{
    REGS regs;
    uint32_t before = crit_hits;
    int rc;

    if ( fd->lfn ) {
        xa_clear( &regs );
        regs.ebx = fd->handle;
        regs.edi = (uint32_t)fd->rec;
        regs.esi = 1;
        rc = xa_dos( &regs, 0x714F );
    } else {
        rc = classic_next( fd, classic_find( fd, NULL ) );
    }
    if ( rc || crit_hits != before ) {
        return 1;
    }
    find_fill( fd );
    return 0;
}

/* 4408h asks the drive table, not the disk, so it spins nothing up:
   0Fh is "no such drive", anything else says it is there */
int drive_exists( int drive )
{
    REGS regs;

    xa_clear( &regs );
    regs.ebx = (uint32_t)drive;
    return xa_dos( &regs, 0x4408 ) != 0x0F;
}
