/*
 * PMDOSPLT.C - the XArchive backend's platform, PM-DOS native.
 *
 * Compiled INSTEAD OF PLATFORM.C (Win32), DOSPLAT.C (DOS/32A) and
 * OS2PLAT.C, and it carries the DOS build's COMPAT.C as well: the few
 * Win32 calls the backend makes through WINDOWS.H, and three that are
 * PM-DOS's own, which ARCFILE.C and NUMFMT.C call where the other
 * builds ask their own systems:
 *
 *   PmMemFree        INT 21h/48h for the impossible, which answers with
 *                    the largest block it could have given
 *   PmNamesNeed83    71A0h on the destination's root: does it hold long
 *                    names?  It does whenever the 71h calls are there
 *   PmThousandsSep   21h/38h by LIBIO.C's xa_country_seps, with the
 *                    buffer in the program's memory - no extender, so
 *                    no detour through real memory
 *
 * A FOLDER IS READ WITH FIND.C's search: 714Eh, so the archive writer
 * gets long names, and the classic 4Eh/4Fh when CONFIG.SYS has LFN=OFF;
 * a size of 4 GB or more (a high half) is "tooBig".  The DOS date and
 * time come out of the search itself; the FILETIME made from them is
 * that stamp read as UTC, which is what the extractor assumes on the
 * way back out - DOS keeps no time zone (see DOSPLAT.C).
 *
 * The FILETIME arithmetic is 64-bit, done in 32-bit pieces (XSYS.H):
 * XARC links none of Watcom's run-time helpers.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "platform.h"
#include "xsys.h"

/* ------------------------------------------------------------------ */
/* the Win32 calls (the DOS build's COMPAT.C)                          */
/* ------------------------------------------------------------------ */

char *xa_lstrcpyn( char *dst, const char *src, int count )
{
    int at;

    if ( count <= 0 ) {
        return dst;
    }
    for ( at = 0; at < count - 1 && src[at]; at++ ) {
        dst[at] = src[at];
    }
    dst[at] = 0;
    return dst;
}

/* ------------------------------------------------------------------ */
/* names between Unicode and the code page in use                      */
/* ------------------------------------------------------------------ */

/* A NAME IN AN ARCHIVE IS UNICODE - a 7z's UTF-16, a RAR5's and a zip's
 * UTF-8, a CAB's when it says so - and a name on a DOS disk is bytes in
 * the code page in use.  Until 2026-12-06 U+0080 to U+00FF became the
 * byte of the same value and the rest '_', whatever the page: an e with
 * an acute accent came out as E9h, a Greek theta in 437, which has the e
 * at 82h.  Now a name goes through the page's table of what 80h to FFh
 * are, the one the kernel turns long names on the disk with:
 * COUNTRY.SYS's table 80h for the country and page in use (6501h), and
 * code page 437's, the kernel's own, with no COUNTRY= line, for a pair
 * without the table and when the file is not found.  A character the
 * page has not got is '_', as the kernel makes it.
 *
 * The kernel hands its table out (21h/F1h AL=2Ch, since 2026-12-07),
 * from whichever file COUNTRY= named.  A kernel from before the call
 * answers 1, and then the file is read here, from where that kernel
 * looks for it unless COUNTRY= named another: beside the interpreter
 * (COMSPEC), then in the root of the boot drive. */
static const WCHAR cp437_high[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,     /* 80h */
    0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,     /* 90h */
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,     /* A0h */
    0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,     /* B0h */
    0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,     /* C0h */
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B,     /* D0h */
    0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,     /* E0h */
    0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,     /* F0h */
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0
};

static WCHAR cp_high[128];          /* the page in use's 80h-FFh */
static int   cp_ready;

/* 'want' bytes at 'where' in the file; 1 if they were all there */
static int read_at( FILE *fp, uint32_t where, void *buf, size_t want )
{
    return fseek( fp, (long)where, SEEK_SET ) == 0 && fread( buf, 1, want, fp ) == want;
}

/* COUNTRY.SYS (MS-DOS's layout, PMDOS.INC's CSYS_) at 'path': the
   UCS-2 table of the pair 'country' and 'page' into cp_high.  1 if the
   file has the pair and the pair has the table */
static int table_from( const char *path, unsigned int country, unsigned int page )
{
    FILE    *fp = fopen( path, "rb" );
    uint8_t  rec[16];
    uint32_t at, pairs, tables, data;
    int      found = 0;

    if ( fp == NULL ) {
        return 0;
    }
    /* FFh 'COUNTRY', kind 1 at 12h, and where the list of pairs is at 13h */
    if ( !read_at( fp, 0, rec, 16 ) || rec[0] != 0xFF || memcmp( rec + 1, "COUNTRY", 7 ) != 0 ||
         !read_at( fp, 0x12, rec, 5 ) || rec[0] != 1 ) {
        fclose( fp );
        return 0;
    }
    at = RD32( rec + 1 );
    if ( !read_at( fp, at, rec, 2 ) ) {
        fclose( fp );
        return 0;
    }
    /* each pair: its length, country, page, ... and where its tables are */
    for ( pairs = RD16( rec ), at += 2; pairs > 0 && pairs <= 512; pairs--, at += RD16( rec ) + 2 ) {
        if ( !read_at( fp, at, rec, 14 ) ) {
            break;
        }
        if ( RD16( rec + 2 ) != country || RD16( rec + 4 ) != page ) {
            continue;
        }
        /* its tables: a length, the table's number and where it is */
        at = RD32( rec + 10 );
        if ( !read_at( fp, at, rec, 2 ) ) {
            break;
        }
        for ( tables = RD16( rec ), at += 2; tables > 0 && tables <= 16; tables--, at += RD16( rec ) + 2 ) {
            if ( !read_at( fp, at, rec, 8 ) ) {
                break;
            }
            if ( RD16( rec + 2 ) != 0x80 ) {
                continue;
            }
            /* FFh, a seven-letter name, the length and 128 words, which
               are little-endian there as a WCHAR is here */
            data = RD32( rec + 4 );
            if ( read_at( fp, data, rec, 10 ) && rec[0] == 0xFF && RD16( rec + 8 ) >= 256 &&
                 read_at( fp, data + 10, cp_high, sizeof( cp_high ) ) ) {
                found = 1;
            }
            break;
        }
        break;
    }
    fclose( fp );
    return found;
}

/* the table of the page in use: worked out at the first name, as no
   code page changes while XARC runs */
static const WCHAR *page_table( void )
{
    REGS        regs;
    uint8_t     info[41];
    char        path[128];
    const char *shell = getenv( "COMSPEC" );
    unsigned    country, page;
    int         cut = 0, at, rc;

    if ( cp_ready ) {
        return cp_high;
    }
    cp_ready = 1;

    /* 21h/F1h AL=2Ch: the kernel's own table, from whichever file */
    xa_clear( &regs );
    regs.edi = (uint32_t)cp_high;
    rc = xa_dos( &regs, 0xF12C );
    if ( rc == 0 ) {
        return cp_high;
    }
    memcpy( cp_high, cp437_high, sizeof( cp_high ) );
    if ( rc != 1 ) {
        return cp_high;                     /* 1: a kernel before the call */
    }

    /* 6501h: the country and the code page in use */
    xa_clear( &regs );
    regs.ebx = 0xFFFF;
    regs.edx = 0xFFFF;
    regs.ecx = sizeof( info );
    regs.edi = (uint32_t)info;
    if ( xa_dos( &regs, 0x6501 ) != 0 ) {
        return cp_high;
    }
    country = RD16( info + 3 );
    page = RD16( info + 5 );
    if ( page == 437 && country == 1 ) {
        return cp_high;                     /* the kernel's own, built in */
    }

    /* beside the interpreter, then the boot drive's root */
    if ( shell != NULL && strlen( shell ) < sizeof( path ) - 12 ) {
        for ( at = 0; shell[at]; at++ ) {
            path[at] = shell[at];
            if ( shell[at] == '\\' || shell[at] == ':' ) {
                cut = at + 1;
            }
        }
        strcpy( path + cut, "COUNTRY.SYS" );
        if ( cut > 0 && table_from( path, country, page ) ) {
            return cp_high;
        }
    }
    xa_clear( &regs );
    if ( xa_dos( &regs, 0x3305 ) == 0 && (regs.edx & 0xFF) >= 1 && (regs.edx & 0xFF) <= 26 ) {
        path[0] = (char)( 'A' + (regs.edx & 0xFF) - 1 );
        strcpy( path + 1, ":\\COUNTRY.SYS" );
        if ( table_from( path, country, page ) ) {
            return cp_high;
        }
    }
    memcpy( cp_high, cp437_high, sizeof( cp_high ) );     /* a part-read table goes */
    return cp_high;
}

int WideCharToMultiByte( unsigned cp, DWORD flags, const WCHAR *wstr, int wlen,
                         char *dst, int dstBytes, const char *defChar, int *usedDef )
{
    const WCHAR *high = page_table();
    int at = 0, index;

    (void)cp; (void)flags; (void)wlen; (void)defChar; (void)usedDef;
    if ( dstBytes <= 0 ) {
        return 0;
    }
    while ( wstr[at] && at < dstBytes - 1 ) {
        if ( wstr[at] < 0x80 ) {
            dst[at] = (char)wstr[at];
        } else {
            dst[at] = '_';
            for ( index = 0; index < 128; index++ ) {
                if ( high[index] == wstr[at] ) {
                    dst[at] = (char)( 0x80 + index );
                    break;
                }
            }
        }
        at++;
    }
    dst[at] = 0;
    return at + 1;
}

/* srcLen -1 means "up to and including the NUL", and the count returned
   includes it, as Win32's does */
int MultiByteToWideChar( unsigned cp, DWORD flags, const char *src, int srcLen,
                         WCHAR *wdst, int wdstChars )
{
    const WCHAR *high = page_table();
    int at, len = srcLen < 0 ? (int)strlen( src ) + 1 : srcLen;
    unsigned char byte;

    (void)cp; (void)flags;
    for ( at = 0; at < len && at < wdstChars; at++ ) {
        byte = (unsigned char)src[at];
        wdst[at] = byte < 0x80 ? (WCHAR)byte : high[byte - 0x80];
    }
    return at;
}

#define DAYS_1601_TO_1970   134774UL
#define TICKS_PER_SEC       10000000UL

BOOL SystemTimeToFileTime( const SYSTEMTIME *st, FILETIME *ft )
{
    long days = xa_days_from_civil( st->wYear, st->wMonth, st->wDay );
    uint32_t tod = (uint32_t)st->wHour * 3600UL + (uint32_t)st->wMinute * 60UL + st->wSecond;
    uint64_t secs, ticks, upper;

    if ( days + (long)DAYS_1601_TO_1970 < 0 ) {
        return FALSE;                       /* before 1601 */
    }
    secs = xa_mul32( (uint32_t)(days + (long)DAYS_1601_TO_1970), 86400UL ) + tod;
    /* seconds times ten million, the high half and the low half apart */
    ticks = xa_mul32( xa_lo32( secs ), TICKS_PER_SEC );
    upper = xa_mul32( xa_hi32( secs ), TICKS_PER_SEC );
    ticks = ticks + xa_make64( xa_lo32( upper ), 0 );
    ft->dwLowDateTime = xa_lo32( ticks );
    ft->dwHighDateTime = xa_hi32( ticks );
    return TRUE;
}

BOOL FileTimeToSystemTime( const FILETIME *ft, SYSTEMTIME *st )
{
    uint64_t ticks = xa_make64( ft->dwHighDateTime, ft->dwLowDateTime );
    uint32_t tod;
    long days;
    int year, month, day;

    xa_div64( &ticks, TICKS_PER_SEC );      /* seconds since 1601 */
    tod = xa_div64( &ticks, 86400UL );      /* and days */
    days = (long)xa_lo32( ticks ) - (long)DAYS_1601_TO_1970;
    xa_civil_from_days( days, &year, &month, &day );
    st->wYear = (WORD)year;
    st->wMonth = (WORD)month;
    st->wDay = (WORD)day;
    st->wHour = (WORD)(tod / 3600);
    st->wMinute = (WORD)(tod % 3600 / 60);
    st->wSecond = (WORD)(tod % 60);
    st->wMilliseconds = 0;
    st->wDayOfWeek = (WORD)((days % 7 + 11) % 7);     /* 1970-01-01: Thursday */
    return TRUE;
}

/* DOS has no time zone: see the header */
BOOL FileTimeToLocalFileTime( const FILETIME *ft, FILETIME *lft )
{
    *lft = *ft;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* stamps and attributes                                               */
/* ------------------------------------------------------------------ */

/* 716Ch or 3Dh, for reading - which is enough for 5701h, and works on a
   file that is already read-only; a folder cannot be opened and keeps
   the time it has, as under DOS */
static int open_read( const char *path, uint32_t *handle )
{
    REGS regs;
    int rc = -1;

    if ( xa_lfn ) {
        xa_clear( &regs );
        regs.esi = (uint32_t)path;
        regs.edx = 0x01;
        regs.flags = 1;
        rc = xa_dos( &regs, 0x716C );
        if ( rc == 0x7100 ) {
            rc = -1;
        }
    }
    if ( rc < 0 ) {
        xa_clear( &regs );
        regs.edx = (uint32_t)path;
        rc = xa_dos( &regs, 0x3D00 );
    }
    *handle = AX( regs );
    return rc;
}

static void apply_stamp( const char *path, uint16_t date, uint16_t clock )
{
    REGS regs;
    uint32_t handle;

    if ( open_read( path, &handle ) != 0 ) {
        return;
    }
    xa_clear( &regs );
    regs.ebx = handle;
    regs.ecx = clock;
    regs.edx = date;
    xa_dos( &regs, 0x5701 );
    xa_clear( &regs );
    regs.ebx = handle;
    xa_dos( &regs, 0x3E00 );
}

void SetFileDosMTime( const char *path, WORD dosDate, WORD dosTime )
{
    if ( dosDate == 0 && dosTime == 0 ) {
        return;
    }
    apply_stamp( path, dosDate, dosTime );
}

void SetFileMTime( const char *path, const FILETIME *ft )
{
    SYSTEMTIME st;

    if ( !FileTimeToSystemTime( ft, &st ) || st.wYear < 1980 || st.wYear > 2107 ) {
        return;                             /* outside the DOS epoch */
    }
    apply_stamp( path, (uint16_t)(((st.wYear - 1980) << 9) | (st.wMonth << 5) | st.wDay),
                 (uint16_t)((st.wHour << 11) | (st.wMinute << 5) | (st.wSecond >> 1)) );
}

/* 7143h, or 43h: BL / AL 0 to read into CX, 1 to set from CX */
static int attr_call( const char *path, int set, uint16_t *attr )
{
    REGS regs;
    int rc = -1;

    if ( xa_lfn ) {
        xa_clear( &regs );
        regs.edx = (uint32_t)path;
        regs.ebx = (uint32_t)set;
        regs.ecx = *attr;
        regs.flags = 1;
        rc = xa_dos( &regs, 0x7143 );
        if ( rc == 0x7100 ) {
            rc = -1;
        }
    }
    if ( rc < 0 ) {
        xa_clear( &regs );
        regs.edx = (uint32_t)path;
        regs.ecx = *attr;
        rc = xa_dos( &regs, 0x4300 | (uint32_t)set );
    }
    if ( rc == 0 && !set ) {
        *attr = (uint16_t)(regs.ecx & 0xFFFF);
    }
    return rc;
}

/* R, H, S and A as the archive had them; a folder takes only H and S,
   and one with neither is left alone (see PLATFORM.H) */
void SetFileDosAttr( const char *path, DWORD attr, int isDir )
{
    uint16_t now = 0, want;

    if ( isDir ) {
        attr &= 0x02 | 0x04;
        if ( attr == 0 || attr_call( path, 0, &now ) != 0 ) {
            return;
        }
        attr |= now & (0x01 | 0x20);
    } else {
        attr &= 0x01 | 0x02 | 0x04 | 0x20;
    }
    want = (uint16_t)attr;
    attr_call( path, 1, &want );
}

void ClearFileAttr( const char *path )
{
    uint16_t attr = 0;

    if ( attr_call( path, 0, &attr ) != 0 || !(attr & (0x01 | 0x02 | 0x04)) ) {
        return;
    }
    attr &= 0x20;
    attr_call( path, 1, &attr );
}

void ClearArchiveBit( const char *path )
{
    uint16_t attr = 0;

    if ( attr_call( path, 0, &attr ) != 0 || !(attr & 0x20) ) {
        return;
    }
    attr &= 0x01 | 0x02 | 0x04;
    attr_call( path, 1, &attr );
}

/* Win32-only shell helpers: nothing here calls them */
int  IsModernShell( void )            { return 0; }
void InitCtl3d( HINSTANCE hInst )     { (void)hInst; }
void CleanupCtl3d( HINSTANCE hInst )  { (void)hInst; }

/* No paging: what malloc hands over is RAM (see PLATFORM.H) */
DWORD PlatPhysFree( void ) { return 0; }

/* ------------------------------------------------------------------ */
/* files of 2 GB to 4 GB (PLATFORM.H)                                  */
/* ------------------------------------------------------------------ */

/* The kernel takes every 32-bit position and needs no flag on the open
   (INT21.INC f42_set; a write stops at FFFFFFFFh), and LIBIO.C keeps its
   positions in 32 bits unsigned. */
FILE *PlatOpen( const char *path, const char *mode )
{
    return fopen( path, mode );
}

int PlatSeek( FILE *f, uint32_t pos )
{
    return xa_seek_to( f, pos );
}

int PlatLength( FILE *f, uint32_t *len )
{
    *len = 0;
    return xa_length( f, len ) == 0 ? 0 : -1;
}

int PlatTruncate( FILE *f, uint32_t len )
{
    return xa_truncate( f, len );
}

uint32_t PlatFileMax( void )
{
    return PLAT_FILE_4GB;
}

/* ------------------------------------------------------------------ */
/* reading a folder                                                    */
/* ------------------------------------------------------------------ */

#define FIND_ALL    0x37        /* all but the volume label */

/* FIND.C's search, kept between the calls in a block of its own; its
   size is 64 bits, and "tooBig" is a high half: 4 GB or more */
static void plat_fill( const FIND *fd, PlatFind *find )
{
    SYSTEMTIME st;

    strncpy( find->name, fd->name, PLAT_NAME_MAX - 1 );
    find->name[PLAT_NAME_MAX - 1] = 0;
    find->attr = fd->attr & 0x3F;
    if ( find->attr & 0x10 ) {
        find->size = 0;
        find->tooBig = 0;
    } else {
        find->size = xa_lo32( fd->size );
        find->tooBig = xa_hi32( fd->size ) != 0;
    }
    find->dosDate = fd->date;
    find->dosTime = fd->time;

    st.wYear = (WORD)(((find->dosDate >> 9) & 0x7F) + 1980);
    st.wMonth = (WORD)((find->dosDate >> 5) & 0x0F);
    st.wDay = (WORD)(find->dosDate & 0x1F);
    st.wHour = (WORD)((find->dosTime >> 11) & 0x1F);
    st.wMinute = (WORD)((find->dosTime >> 5) & 0x3F);
    st.wSecond = (WORD)((find->dosTime & 0x1F) * 2);
    st.wMilliseconds = 0;
    st.wDayOfWeek = 0;
    if ( st.wMonth < 1 ) {
        st.wMonth = 1;
    }
    if ( st.wDay < 1 ) {
        st.wDay = 1;
    }
    SystemTimeToFileTime( &st, &find->mtime );
}

void *PlatFindFirst( const char *pattern, PlatFind *f )
{
    FIND *search = (FIND *)malloc( sizeof( FIND ) );

    if ( search == NULL ) {
        return NULL;
    }
    if ( find_first( pattern, FIND_ALL, search ) != 0 ) {
        free( search );
        return NULL;
    }
    plat_fill( search, f );
    return search;
}

int PlatFindNext( void *h, PlatFind *f )
{
    FIND *search = (FIND *)h;

    if ( find_next( search ) != 0 ) {
        return 0;
    }
    plat_fill( search, f );
    return 1;
}

void PlatFindClose( void *h )
{
    FIND *search = (FIND *)h;

    if ( search == NULL ) {
        return;
    }
    find_close( search );
    free( search );
}

/* ------------------------------------------------------------------ */
/* PM-DOS's own: see the header                                        */
/* ------------------------------------------------------------------ */

unsigned int PmMemFree( void )
{
    REGS regs;

    xa_clear( &regs );
    regs.ebx = 0xFFFFFFF0UL;
    if ( xa_dos( &regs, 0x4800 ) == 0 ) {
        /* it cannot have given that much; if it did, it has it back */
        regs.edx = regs.eax;
        xa_dos( &regs, 0x4900 );
        return 0;
    }
    return (unsigned int)regs.ebx;
}

int PmNamesNeed83( const char *path )
{
    REGS regs;
    char root[4], fs[32];
    int rc;

    if ( !xa_lfn ) {
        return 1;
    }
    if ( path && path[0] && path[1] == ':' ) {
        root[0] = path[0];
        root[1] = ':';
        root[2] = '\\';
        root[3] = 0;
    } else {
        root[0] = '\\';
        root[1] = 0;
    }
    xa_clear( &regs );
    regs.edx = (uint32_t)root;
    regs.edi = (uint32_t)fs;
    regs.ecx = sizeof( fs );
    regs.flags = 1;
    rc = xa_dos( &regs, 0x71A0 );
    if ( rc == 0x7100 ) {
        xa_lfn = 0;
        return 1;
    }
    if ( rc != 0 ) {
        return 0;               /* the calls are there: the volume will be too */
    }
    return (regs.ecx & 0xFFFF) <= 12;
}

/* LIBIO.C reads 21h/38h for TREEVIEW as well */
int PmThousandsSep( char *buf, int size )
{
    char thou[3];

    if ( !(xa_country_seps( thou, NULL ) & 1) || (int)strlen( thou ) >= size ) {
        return 0;
    }
    strcpy( buf, thou );
    return 1;
}
