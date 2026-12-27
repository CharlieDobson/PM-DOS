/*
 * MAIN.C - FSCONV: the command line, the checks, the question, the
 * order of the work and the ends.
 *
 *   FSCONV drive:
 *
 * The drive must be a local FAT16 drive of 512-byte sectors, 512MB or
 * larger, with no errors on it, no file open on it, no mounted image's
 * file on it, and enough free space for what has to move and for the
 * new directories.
 * FSCONV says what the drive will be and asks; then:
 *
 *   1. MOVE.C clears the old clusters where the FAT32 tables go
 *   2. NEWFAT.C writes the FAT32 directories, FATs, FSInfo and stage 2
 *      into space FAT16 does not use
 *   3. one boot sector makes the drive FAT32, and the kernel mounts it
 *   4. the reserved sectors are put where FAT32 drives have them, and
 *      the partition gets a FAT32 type
 *
 * Until step 3 the drive is FAT16, and sound after each write; after
 * it, FAT32.  Every way out says which of the two the drive is.
 *
 * Exit codes are fsconv.h's EX_*.
 */
#include "fsconv.h"

#define ST_READING      0       /* nothing written                        */
#define ST_WRITING      1       /* written, still FAT16                   */
#define ST_COMMITTED    2       /* FAT32                                  */

int drive;
int flag_kept;

static int      state = ST_READING;
static int      locked;
static int      out_dev;        /* standard output is not a file          */
static int      line_open;      /* a progress line has no line end yet    */
static char     drv_name[3];    /* "D:"                                   */
static uint32_t work_total, work_done, last_pct = 0xFFFFFFFFul;
static char     cwd[PATH_MAX];
static int      cwd_kept;

/* ------------------------------------------------------------------ */
/* the ends                                                            */
/* ------------------------------------------------------------------ */

static void line_close( void )
{
    if ( line_open ) {
        out_text( H_OUT, M_CRLF );
        line_open = 0;
    }
}

void finish( int code )
{
    line_close();
    out_flush();
    if ( locked ) {
        sys_reset_drive( drive );
        sys_unlock( drive, 0 );         /* as it was locked: FAT16 */
        locked = 0;
    }
    sys_exit( code );
}

/* what the drive is now, once writing has begun */
static void say_state( void )
{
    if ( state == ST_WRITING ) {
        out_msg( H_ERR, M_STILL16, drv_name, NULL );
    } else if ( state == ST_COMMITTED ) {
        out_msg( H_ERR, M_LATE, drv_name, NULL );
    }
}

static void stop( const char *msg, int code )
{
    line_close();
    out_msg( H_ERR, msg, drv_name, NULL );
    say_state();
    finish( code );
}

void out_of_memory( void )
{
    line_close();
    out_line( H_ERR, M_NOMEM );
    say_state();
    finish( EX_MEMORY );
}

/* xalloc asks this before it gives up: FSCONV keeps nothing it could
   give back */
int mem_reclaim( void )
{
    return 0;
}

void disk_fail( int code, int writing )
{
    line_close();
    out_msg( H_ERR, writing ? M_WRITING : M_READING, msg_disk_error( code ), drv_name );
    say_state();
    finish( EX_DISK );
}

void tree_fail( void )
{
    stop( M_ERRORS, EX_ERRORS );
}

void tree_fail_fats( void )
{
    stop( M_FATSDIFFER, EX_ERRORS );
}

void zone_bad_fail( void )
{
    stop( M_BADZONE, EX_NOTHING );
}

void changed_fail( void )
{
    stop( M_CHANGED, EX_DISK );
}

void verify_fail( void )
{
    stop( M_VERIFY, EX_DISK );
}

void commit_refused( void )
{
    stop( M_REFUSED, EX_DISK );
}

void committed( void )
{
    state = ST_COMMITTED;
}

/* "nn percent completed.", on the screen and not into a file */
void work_add( uint32_t units )
{
    uint64_t prod;
    uint32_t pct;
    char num[12];

    work_done += units;
    if ( !out_dev || work_total == 0 ) {
        return;
    }
    prod = mul32( work_done < work_total ? work_done : work_total, 100 );
    div64( &prod, work_total );
    pct = lo32( prod );
    if ( pct == last_pct ) {
        return;
    }
    last_pct = pct;
    sfmt( num, sizeof( num ), "%u", pct );
    out_text( H_OUT, "\r" );
    out_fill( H_OUT, M_PERCENT, num, NULL, NULL );
    out_flush();
    line_open = 1;
}

/* ------------------------------------------------------------------ */
/* the command line and the drive                                      */
/* ------------------------------------------------------------------ */

/* the word at "cur" as an invalid parameter */
static void bad_parm( const char *cur )
{
    char word[64];
    unsigned int len = 0;

    while ( cur[len] && cur[len] != ' ' && cur[len] != '\t' && len < sizeof( word ) - 1 ) {
        word[len] = cur[len];
        len++;
    }
    word[len] = 0;
    out_msg( H_ERR, M_BADPARM, word, NULL );
    finish( EX_NOTHING );
}

static const char *skip_blanks( const char *cur )
{
    while ( *cur == ' ' || *cur == '\t' ) {
        cur++;
    }
    return cur;
}

static void parse_cmdline( void )
{
    const char *cur = sys_cmdline(), *scan;
    int letter;

    for ( scan = cur; *scan; scan++ ) {
        if ( scan[0] == '/' && scan[1] == '?' ) {
            out_text( H_OUT, M_HELP );
            finish( EX_DONE );
        }
    }
    cur = skip_blanks( cur );
    if ( *cur == 0 || *cur == '\r' ) {
        out_line( H_ERR, M_NOPARM );
        finish( EX_NOTHING );
    }
    letter = ch_upper( (uint8_t)cur[0] );
    if ( letter < 'A' || letter > 'Z' || cur[1] != ':' ||
         (cur[2] != 0 && cur[2] != ' ' && cur[2] != '\t' && cur[2] != '\r') ) {
        bad_parm( cur );
    }
    drive = letter - 'A';
    drv_name[0] = (char)letter;
    drv_name[1] = ':';
    drv_name[2] = 0;
    cur = skip_blanks( cur + 2 );
    if ( *cur != 0 && *cur != '\r' ) {
        bad_parm( cur );
    }
}

/* Nothing else may be using the drive's clusters: asked with the other
   checks, and again after the answer, since a resident program can open
   a file while the question waits. */
static void check_in_use( void )
{
    int image;
    char image_name[3];

    /* A mounted image is read and written at the sectors its file had
       when it was mounted, and the kernel knows the file by the number
       of its first cluster.  FSCONV moves clusters and numbers every
       one again, so the mount would be left on the wrong sectors. */
    image = sys_image_on( drive );
    if ( image >= 0 ) {
        image_name[0] = (char)('A' + image);
        image_name[1] = ':';
        image_name[2] = 0;
        line_close();
        out_msg( H_ERR, M_IMAGE, drv_name, image_name );
        finish( EX_NOTHING );
    }
    /* An open file's table entry holds its directory sector and its
       clusters, and would write to where they were.  A kernel that
       cannot count (-1) is older than the call, and is not stopped
       on: the lock is taken the same way (D32DISK.C). */
    if ( sys_open_files( drive ) > 0 ) {
        stop( M_OPEN, EX_NOTHING );
    }
}

static void check_drive( void )
{
    int type = sys_drive_type( drive ), real, width, handle;
    DRVREC rec;
    int have_rec;

    if ( type == DRV_INVALID ) {
        out_line( H_ERR, M_BADDRV );
        finish( EX_NOTHING );
    }
    have_rec = sys_drive_rec( drive, &rec ) == 0;
    if ( type == DRV_REMOTE ) {
        if ( (have_rec && (rec.flags & DRVF_CDROM)) || sys_fs_width( drive ) == 0 ) {
            out_line( H_ERR, M_NOCD );
        } else {
            out_line( H_ERR, M_NONET );
        }
        finish( EX_NOTHING );
    }
    real = sys_truename_drive( drive );
    if ( type == DRV_SUBST || (real >= 0 && real != drive) ) {
        out_line( H_ERR, M_SUBST );
        finish( EX_NOTHING );
    }

    sys_reset_drive( drive );
    width = sys_fs_width( drive );
    if ( width == 32 ) {
        stop( M_ISFAT32, EX_NOTHING );
    }
    if ( type == DRV_EXFAT || width != 16 || vol_open( drive, FV_CLEAR | FV_NEED_DPB ) != 0 ) {
        stop( M_NOTFAT16, EX_NOTHING );
    }
    if ( vol.fattype == 32 ) {
        stop( M_ISFAT32, EX_NOTHING );
    }
    if ( vol.fattype != 16 ) {
        stop( M_NOTFAT16, EX_NOTHING );
    }
    if ( vol.bps != 512 ) {
        stop( M_SECSIZE, EX_NOTHING );
    }
    if ( vol.tot_sec < FAT32_MIN ) {
        stop( M_SMALL, EX_NOTHING );
    }
    /* the boot sector itself must give the BPB, and the volume must fit
       in its partition */
    if ( !vol.boot_ok || (have_rec && rec.secs != 0 && vol.tot_sec > rec.secs) ) {
        stop( M_ODD, EX_NOTHING );
    }
    for ( handle = 0; handle <= 2; handle++ ) {
        if ( sys_handle_drive( handle ) == drive ) {
            stop( M_REDIR, EX_NOTHING );
        }
    }
    check_in_use();
}

/* ------------------------------------------------------------------ */
/* the question                                                        */
/* ------------------------------------------------------------------ */

static void plan_say( void )
{
    char size[32], bytes[32];
    uint32_t used = new_used();

    fmt_bytes( vol.bpc, size );
    fmt_bytes( mul32( fat_count_free(), vol.bpc ), bytes );
    out_msg3( H_OUT, M_OLDFS, drv_name, size, bytes );
    fmt_bytes( nv.bpc, size );
    fmt_bytes( mul32( used < nv.nclus ? nv.nclus - used : 0, nv.bpc ), bytes );
    out_msg3( H_OUT, M_NEWFS, drv_name, size, bytes );
    out_line( H_OUT, M_NOUNDO );
    out_text( H_OUT, M_CRLF );
}

/* Y goes on, N or the end of redirected input ends FSCONV; ^C here ends
   it too (SYS_*.C) */
static void ask( void )
{
    char buf[2];
    int got, answer;

    for ( ;; ) {
        out_fill( H_OUT, M_ASK, drv_name, NULL, NULL );
        out_flush();
        sys_prompt( 1 );
        got = sys_read_line( buf, 1 );
        sys_prompt( 0 );
        out_text( H_OUT, M_CRLF );
        if ( got < 0 ) {
            finish( EX_NOTHING );
        }
        answer = got ? ch_upper( (uint8_t)buf[0] ) : 0;
        if ( answer == 'Y' ) {
            return;
        }
        if ( answer == 'N' ) {
            finish( EX_NOTHING );
        }
    }
}

/* ------------------------------------------------------------------ */
/* main sequence                                                       */
/* ------------------------------------------------------------------ */

void fsconv_main( void )
{
    COUNTRY country;
    uint32_t need, have;
    char bytes[32];
    int rc;

    if ( sys_init() != 0 ) {
        sys_exit( EX_NOTHING );
    }
    if ( !sys_pmneeds( FSCONV_NEEDS_PMDOS, "FSCONV" ) ) {
        sys_exit( EX_NOTHING );
    }
    mem_set( &country, 0, sizeof( country ) );
    country.thou_sep = ',';
    sys_get_country( &country );
    fmt_group_set( country.thou_sep );
    out_dev = sys_out_is_device();
    parse_cmdline();
    check_drive();

    flag_kept = (sys_vol_flags( drive ) & VLS_KEPT) != 0;
    if ( sys_vol_flags( drive ) & VLS_HOLD ) {
        stop( M_NOTCLEAN, EX_ERRORS );
    }
    if ( sys_lock( drive, 0 ) != 0 ) {
        stop( M_NOLOCK, EX_NOTHING );
    }
    locked = 1;
    rc = boot_keep();
    if ( rc != 0 ) {
        disk_fail( rc, 0 );
    }

    out_msg( H_OUT, M_READ, drv_name, NULL );
    out_flush();
    fat16_load();
    if ( plan_layout() != 0 ) {
        stop( M_ODD, EX_NOTHING );
    }
    tree_read();
    need = in_zone + hosts_needed();
    have = free_above_zone();
    if ( have < need ) {
        fmt_bytes( mul32( need - have, vol.bpc ), bytes );
        line_close();
        out_msg( H_ERR, M_NOROOM, drv_name, bytes );
        finish( EX_NOROOM );
    }
    out_text( H_OUT, M_CRLF );
    plan_say();
    ask();
    check_in_use();

    /* the drive's current directory is held as a cluster: the root has
       none, and the remount puts it there anyway */
    cwd_kept = sys_get_cwd( drive, cwd, sizeof( cwd ) ) == 0;
    sys_chdir( drive, "" );
    state = ST_WRITING;
    out_text( H_OUT, M_CRLF );
    out_msg( H_OUT, M_CONVERTING, drv_name, NULL );
    work_total = in_zone + positions + nv.spf + 1;
    work_add( 0 );
    zone_clear();
    fat32_make();
    fat32_commit();
    fat32_finish();
    newfat_free();
    walk_free();
#ifdef HOSTBUILD
    if ( sys_getenv( "FCHEAP" ) != NULL ) {
        sfmt( bytes, sizeof( bytes ), "heap in use: %u\n", heap_in_use() );
        out_text( H_OUT, bytes );
    }
#endif
    line_close();
    if ( cwd_kept && cwd[0] ) {
        sys_chdir( drive, cwd );
    }
    out_msg( H_OUT, M_DONE, drv_name, NULL );
    finish( EX_DONE );
}
