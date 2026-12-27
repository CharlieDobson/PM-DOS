/*
 * SYS_NT.C - Win32 console host for testing FSCONV against disk images
 * on a development machine.  Not part of the DOS product: MKHOST.CMD
 * builds it as FSCONVNT.EXE.
 *
 *   FSCONVNT @image [@yes] [fsconv arguments]
 *
 * The image holds one FAT volume, at sector 0 or in the first partition
 * of a hard disk image.  It is drive C:.  @yes answers the question Y;
 * otherwise the answer is read from standard input.
 *
 * THE KERNEL's part is played by this file: the drive is "mounted" by
 * reading its boot sector and deciding FAT12, FAT16 or FAT32 by the
 * cluster count, as PM-DOS's fat_mount does, and the partition table is
 * the image's own sector 0.
 *
 * THE POWER CUT.  FCCRASH=n in the environment ends the program at its
 * n-th write, before the write is made - FCTORN=k lets the first k
 * sectors of that write through first.  The exit code is then 99.
 * FCWFAIL=n makes the n-th write fail with nothing written.  FCWLOG=1
 * says each write.
 */
#include "fsconv.h"

#define WINAPI __stdcall
typedef void *HANDLE;

HANDLE   WINAPI GetStdHandle( uint32_t std_handle );
int      WINAPI WriteFile( HANDLE file, const void *buf, uint32_t len, uint32_t *written, void *overlapped );
int      WINAPI ReadFile( HANDLE file, void *buf, uint32_t len, uint32_t *got, void *overlapped );
uint32_t WINAPI GetFileType( HANDLE file );
char *   WINAPI GetCommandLineA( void );
void     WINAPI ExitProcess( uint32_t code );
HANDLE   WINAPI CreateFileA( const char *name, uint32_t acc, uint32_t share, void *sa, uint32_t disp, uint32_t flags,
                             HANDLE templ );
int      WINAPI CloseHandle( HANDLE handle );
uint32_t WINAPI SetFilePointer( HANDLE file, int32_t lo, int32_t *hi, uint32_t method );
void *   WINAPI VirtualAlloc( void *addr, uint32_t size, uint32_t type, uint32_t prot );
uint32_t WINAPI GetEnvironmentVariableA( const char *name, char *buf, uint32_t size );

#define STD_INPUT   ((uint32_t)-10)
#define STD_OUTPUT  ((uint32_t)-11)
#define STD_ERROR   ((uint32_t)-12)
#define BAD_HANDLE  ((HANDLE)-1)
#define FTYPE_DISK  1
#define THE_DRIVE   2
#define THE_DISK    0x80

static char         tail[1024];
static HANDLE       img = BAD_HANDLE;
static uint32_t     img_base;           /* where the volume starts: a partition */
static uint32_t     img_len;            /* ...and its length, 0 = no table */
static int          answer_yes;
static unsigned int crash_at, torn, writes, fail_at;
static int          write_log;

int main( void )
{
    fsconv_main();
    return 255;
}

static void err( const char *msg )
{
    sys_put( H_ERR, msg, str_len( msg ) );
}

static unsigned int env_number( const char *name )
{
    const char *text = sys_getenv( name );
    unsigned int val = 0;

    for ( ; text && *text >= '0' && *text <= '9'; text++ ) {
        val = val * 10 + (unsigned int)(*text - '0');
    }
    return val;
}

static int harness_option( const char *tok )
{
    uint8_t sec[512];
    uint32_t got;

    if ( str_icmp( tok, "@yes" ) == 0 ) {
        answer_yes = 1;
        return 0;
    }
    if ( tok[1] == 0 || img != BAD_HANDLE ) {
        return -1;
    }
    img = CreateFileA( tok + 1, 0xC0000000ul, 3, NULL, 3, 0x80, NULL );
    if ( img == BAD_HANDLE ) {
        return -1;
    }
    if ( SetFilePointer( img, 0, NULL, 0 ) == 0 && ReadFile( img, sec, 512, &got, NULL ) && got == 512 ) {
        /* a hard disk image: the volume is its first partition */
        if ( !(RD16( sec + 11 ) == 512 && sec[13] && RD16( sec + 14 ) && sec[16]) &&
             sec[510] == 0x55 && sec[511] == 0xAA && sec[446 + 4] != 0 ) {
            img_base = RD32( sec + 446 + 8 );
            img_len = RD32( sec + 446 + 12 );
        }
    }
    return 0;
}

int sys_init( void )
{
    const char *cur = GetCommandLineA();
    char tok[300];
    int len;

    if ( *cur == '"' ) {
        for ( cur++; *cur && *cur != '"'; cur++ ) {
        }
        if ( *cur ) {
            cur++;
        }
    } else {
        while ( *cur && *cur != ' ' && *cur != '\t' ) {
            cur++;
        }
    }
    for ( ;; ) {
        while ( *cur == ' ' || *cur == '\t' ) {
            cur++;
        }
        if ( *cur != '@' ) {
            break;
        }
        for ( len = 0; *cur && *cur != ' ' && *cur != '\t' && len < 299; ) {
            tok[len++] = *cur++;
        }
        tok[len] = 0;
        if ( harness_option( tok ) != 0 ) {
            err( "FSCONVNT: bad harness option or image: " );
            err( tok );
            err( "\r\n" );
            return -1;
        }
    }
    if ( img == BAD_HANDLE ) {
        err( "usage: FSCONVNT @image [@yes] [fsconv arguments]\r\n" );
        return -1;
    }
    tail[0] = ' ';
    str_cpyn( tail + 1, cur, sizeof( tail ) - 1 );
    crash_at = env_number( "FCCRASH" );
    torn = env_number( "FCTORN" );
    fail_at = env_number( "FCWFAIL" );
    write_log = env_number( "FCWLOG" ) != 0;
    return 0;
}

const char *sys_cmdline( void )
{
    return tail;
}

const char *sys_getenv( const char *name )
{
    static char value[4][512];
    static int next;
    char *buf = value[next];
    uint32_t len = GetEnvironmentVariableA( name, buf, 512 );

    if ( len == 0 || len >= 512 ) {
        return NULL;
    }
    next = (next + 1) & 3;
    return buf;
}

void sys_exit( int code )
{
    if ( img != BAD_HANDLE ) {
        CloseHandle( img );
        img = BAD_HANDLE;
    }
    ExitProcess( (uint32_t)code );
}

void *sys_mem_alloc( unsigned int size )
{
    return VirtualAlloc( NULL, size, 0x3000, 4 );
}

void sys_put( int handle, const char *buf, unsigned int len )
{
    uint32_t written;

    WriteFile( GetStdHandle( handle == H_ERR ? STD_ERROR : STD_OUTPUT ), buf, len, &written, NULL );
}

int sys_read_line( char *buf, int room )
{
    uint32_t got;
    char ch;
    int len = 0;

    if ( answer_yes ) {
        str_cpy( buf, "Y" );
        sys_put( H_OUT, "Y", 1 );
        return 1;
    }
    for ( ;; ) {
        if ( !ReadFile( GetStdHandle( STD_INPUT ), &ch, 1, &got, NULL ) || got == 0 ) {
            buf[len] = 0;
            return len ? len : -1;
        }
        if ( ch == '\n' ) {
            break;
        }
        if ( ch != '\r' && len < room ) {
            buf[len++] = ch;
        }
    }
    buf[len] = 0;
    return len;
}

int sys_out_is_device( void )
{
    return GetFileType( GetStdHandle( STD_OUTPUT ) ) != FTYPE_DISK;
}

int sys_handle_drive( int handle )
{
    (void)handle;
    return -1;
}

void sys_prompt( int on )
{
    (void)on;
}

int sys_break_take( void )
{
    return 0;
}

int sys_pmneeds( uint32_t minimum, const char *name )
{
    (void)minimum;
    (void)name;
    return 1;
}

void sys_get_country( COUNTRY *ctry )
{
    (void)ctry;
}

void sys_get_datetime( uint16_t *dos_date, uint16_t *dos_time )
{
    *dos_date = (uint16_t)(((2026 - 1980) << 9) | (12 << 5) | 25);
    *dos_time = (uint16_t)(12 << 11);
}

/* ------------------------------------------------------------------ */
/* the drive                                                           */
/* ------------------------------------------------------------------ */

int sys_drive_type( int drv )
{
    return drv == THE_DRIVE ? DRV_LOCAL : DRV_INVALID;
}

int sys_truename_drive( int drv )
{
    return drv;
}

int sys_get_cwd( int drv, char *buf, unsigned int max )
{
    (void)drv;
    (void)max;
    buf[0] = 0;
    return 0;
}

int sys_chdir( int drv, const char *dir )
{
    (void)drv;
    (void)dir;
    return 0;
}

/* a disk image on Windows has nothing mounted from it, and no file open
   on it but through this program, which opens none */
int sys_image_on( int drv )
{
    (void)drv;
    return -1;
}

int sys_open_files( int drv )
{
    (void)drv;
    return 0;
}

int sys_lock( int drv, int fat32 )
{
    (void)drv;
    (void)fat32;
    return 0;
}

void sys_unlock( int drv, int fat32 )
{
    (void)drv;
    (void)fat32;
}

void sys_reset_drive( int drv )
{
    (void)drv;
}

int sys_vol_flags( int drv )
{
    (void)drv;
    return 0;
}

static int seek_abs( uint32_t lba )
{
    U64 off;
    int32_t hi;
    uint32_t pos;

    off.whole = mul32( lba, 512 );
    hi = (int32_t)off.parts.hi;
    pos = SetFilePointer( img, (int32_t)off.parts.lo, &hi, 0 );
    return (pos == 0xFFFFFFFFul && off.parts.lo != 0xFFFFFFFFul) ? -1 : 0;
}

static int read_abs( uint32_t lba, uint32_t count, void *buf )
{
    uint32_t got;

    if ( seek_abs( lba ) != 0 || !ReadFile( img, buf, count * 512, &got, NULL ) || got != count * 512 ) {
        return 27;
    }
    return 0;
}

/* every write of sectors, the volume's or the partition table's */
static int write_abs( uint32_t lba, uint32_t count, const void *buf )
{
    uint32_t put;
    char line[80];

    if ( seek_abs( lba ) != 0 ) {
        return 27;
    }
    writes++;
    if ( write_log ) {
        sfmt( line, sizeof( line ), "  write %u: sector %u, %u\r\n", writes, lba, count );
        sys_put( H_OUT, line, str_len( line ) );
    }
    if ( crash_at != 0 && writes >= crash_at ) {
        if ( torn > count ) {
            torn = count;
        }
        if ( torn ) {
            WriteFile( img, buf, torn * 512, &put, NULL );
        }
        CloseHandle( img );
        ExitProcess( 99 );
    }
    if ( fail_at != 0 && writes == fail_at ) {
        return 29;
    }
    if ( !WriteFile( img, buf, count * 512, &put, NULL ) || put != count * 512 ) {
        return 29;
    }
    return 0;
}

int sys_read_sec( int drv, uint32_t lba, uint32_t count, uint32_t bps, void *buf )
{
    (void)bps;
    if ( drv != THE_DRIVE ) {
        return 27;
    }
    return read_abs( img_base + lba, count, buf );
}

int sys_write_sec( int drv, uint32_t lba, uint32_t count, uint32_t bps, const void *buf, int kind )
{
    (void)bps;
    (void)kind;
    if ( drv != THE_DRIVE ) {
        return 19;
    }
    return write_abs( img_base + lba, count, buf );
}

/* the boot sector stands in for the kernel's DPB */
int sys_get_bpb( int drv, uint8_t *sector )
{
    return sys_read_sec( drv, 0, 1, 512, sector ) == 0 ? 0 : -1;
}

/* the width the kernel would mount the volume with: FAT12, FAT16 or
   FAT32 by the cluster count, with fat_mount's checks on the BPB */
int sys_fs_width( int drv )
{
    uint8_t boot[512];
    uint32_t bps, spc, rsvd, nfats, rootsecs, fatsz, tot, data, nclus;

    if ( sys_read_sec( drv, 0, 1, 512, boot ) != 0 ) {
        return 0;
    }
    bps = RD16( boot + 11 );
    spc = boot[13];
    rsvd = RD16( boot + 14 );
    nfats = boot[16];
    if ( bps != 512 || spc == 0 || (spc & (spc - 1)) || rsvd == 0 || nfats == 0 || nfats > 4 ) {
        return 0;
    }
    fatsz = RD16( boot + 22 ) ? RD16( boot + 22 ) : RD32( boot + 36 );
    tot = RD16( boot + 19 ) ? RD16( boot + 19 ) : RD32( boot + 32 );
    rootsecs = (RD16( boot + 17 ) * 32u + 511) / 512;
    data = rsvd + nfats * fatsz + rootsecs;
    if ( fatsz == 0 || data >= tot || (img_len != 0 && tot > img_len) ) {
        return 0;
    }
    nclus = (tot - data) / spc;
    if ( nclus < 4085 ) {
        return 12;
    }
    if ( nclus < 65525 ) {
        return 16;
    }
    if ( RD16( boot + 22 ) != 0 || RD32( boot + 44 ) < 2 || (RD16( boot + 40 ) & 0x0F) >= nfats ) {
        return 0;
    }
    return 32;
}

int sys_remount( int drv )
{
    return sys_fs_width( drv ) ? 0 : -1;
}

int sys_drive_rec( int drv, DRVREC *rec )
{
    if ( drv != THE_DRIVE ) {
        return -1;
    }
    mem_set( rec, 0, sizeof( *rec ) );
    rec->bios = THE_DISK;
    rec->flags = DRVF_PRESENT;
    rec->start = img_base;
    rec->secs = img_len;
    return 0;
}

/* a disk of 1024 cylinders, 255 heads, 63 sectors */
uint32_t sys_disk_chs( int bios )
{
    (void)bios;
    return 1024ul * 255ul * 63ul;
}

int sys_abs_read( int bios, uint32_t lba, void *buf )
{
    if ( bios != THE_DISK ) {
        return -1;
    }
    return read_abs( lba, 1, buf ) == 0 ? 0 : -1;
}

int sys_abs_write( int bios, uint32_t lba, const void *buf )
{
    if ( bios != THE_DISK ) {
        return -1;
    }
    return write_abs( lba, 1, buf ) == 0 ? 0 : -1;
}
