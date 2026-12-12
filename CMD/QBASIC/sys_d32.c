/*
 * SYS_D32.C - QBASIC's system calls, PM-DOS native: what only QBASIC
 * has.  The calls the native programs share are CMD\LIB's D32*.C
 * (D32SYS.H says how a native program calls the kernel): an editor's
 * screen, keyboard, mouse and files, a graphics mode and its DAC, the
 * first megabyte.  What QBASIC asks for beyond those:
 *
 *   21h/F1h AL=13h  is there a coprocessor?  The interpreter's numbers
 *                   are the x87's, and PM-DOS does not emulate one
 *   21h/F0h AL=0Ch  a text mode (WIDTH 40, the 43 and 50 line screens)
 *   2Ah-2Dh         the date and the time, read and set
 *   4B00h           SHELL: another program in a slot of its own, with
 *                   an environment of the program's own
 *   QBasic's cursor, its own shapes, in CGA's lines and scaled as a
 *   VGA BIOS scales them
 *   2524h, 59h      a drive that will not answer: DOSINT.ASM's INT 24h
 *                   handler fails the call and writes the error down
 */
#include "d32sys.h"
#include "sys.h"

void qbasic_main( void );
void __cdecl crit_handler( void );

extern uint32_t crit_hits;      /* DOSINT.ASM: critical errors failed so far */
extern uint16_t crit_code;      /* the last one's INT 24h code (DI) */

static char     tail[300];
static uint32_t crit_told;      /* crit_hits when the last one was told */

void __cdecl dos_entry( void )
{
    qbasic_main();
}

/* ------------------------------------------------------------------ */
/* the program                                                         */
/* ------------------------------------------------------------------ */

int sys_init( void )
{
    char probe[PATH_MAX];
    REGS regs;

    sys_psp_init( tail, sizeof( tail ) );
    /* a drive that will not answer is failed and written down, from the
       first call on (QBASIC.EXE and QBRUN.EXE alike) */
    clear( &regs );
    regs.edx = (uint32_t)crit_handler;
    call21( &regs, 0x2524 );
    sys_get_cwd( sys_get_drive(), probe, sizeof( probe ) );    /* are there long names? */
    return 0;
}

/* A drive that would not answer since the last that was told, in 59h's
   numbers - 19 + the INT 24h code: 19 write-protected, 21 not ready, 31
   general failure - or 0.  The editor's: it asks once before its calls
   to forget older ones, and again after them, whatever calls came
   between. */
int sys_crit_since( void )
{
    if ( crit_hits == crit_told ) {
        return 0;
    }
    crit_told = crit_hits;
    return 19 + (int)(crit_code & 0xFF);
}

/* After a DOS call that failed: the error a drive that would not answer
   made of it, as sys_crit_since() gives it, or 0 when that call was not
   failed in INT 24h.  59h says 83 for a call that was (the call itself
   answers in its own words, an open 3).  A running program's, which asks
   only after a failure. */
int sys_crit_error( void )
{
    REGS regs;

    if ( crit_hits == crit_told ) {
        return 0;
    }
    clear( &regs );
    call21( &regs, 0x5900 );
    if ( AX( regs ) != ERR_FAIL24 ) {
        crit_told = crit_hits;
        return 0;
    }
    return sys_crit_since();
}

const char *sys_environment( void )
{
    const char *env = (const char *)*(uint32_t *)(psp + 0x2C);

    return env != NULL ? env : "\0";
}

/* F1h/03h: the command interpreter the kernel started, for SHELL when
   there is no COMSPEC */
const char *sys_shell( void )
{
    static char name[96];
    REGS regs;

    name[0] = 0;
    clear( &regs );
    regs.edx = (uint32_t)name;
    call21( &regs, F1( 0x03, 0 ) );
    if ( CF( regs ) || name[0] == 0 ) {
        str_cpy( name, "CMD.EXE" );
    }
    return name;
}

/* F1h AL=13h: the kernel's coprocessor flags; FPUF_X87 is bit 0 */
int sys_fpu_present( void )
{
    REGS regs;

    clear( &regs );
    call21( &regs, F1( 0x13, 0 ) );
    return !CF( regs ) && (regs.eax & 0x01) != 0;
}

/* 4B00h: EDX -> the program, EBX -> two pointers, the environment the
   child gets and its command tail.  This program waits in its slot */
/* "env": a block of ASCIIZ strings and an empty one (the kernel copies it
   into the child), or NULL for the one QBasic was given */
int sys_exec( const char *program, const char *args, const char *env )
{
    static uint8_t  tail_buf[132];
    static uint32_t parm[2];
    REGS regs;
    unsigned int len = str_len( args );

    if ( len > 126 ) {
        len = 126;
    }
    tail_buf[0] = (uint8_t)len;
    mem_cpy( tail_buf + 1, args, len );
    tail_buf[1 + len] = 0x0D;
    parm[0] = env != NULL ? (uint32_t)env : *(uint32_t *)(psp + 0x2C);
    parm[1] = (uint32_t)tail_buf;
    clear( &regs );
    regs.edx = (uint32_t)program;
    regs.ebx = (uint32_t)parm;
    call21( &regs, 0x4B00 );
    return result( &regs );
}

/* ------------------------------------------------------------------ */
/* the screen                                                          */
/* ------------------------------------------------------------------ */

/* QBasic's cursor, not the other programs' (D32CON.C's sys_cursor_shape).
   QBasic gives every shape in CGA's terms, as INT 10h AH=01h takes it:
   start and end lines of an 8-line cell - 6-7 in the editor's insert
   mode, 0-7 in overtype, 7-7 on the program's screen, LOCATE's as the
   program gave them - and on a VGA the BIOS's cursor emulation scales a
   shape that ends within those 8 lines to the font's height.  Measured,
   QBasic 1.1 on a 16-line font: 6-7 shows 14-15, 0-7 1-15, 7-7 15-15,
   3-3 7-7, and 12-13 stays 12-13; on the 8-line font of 43 and 50 lines
   nothing is scaled.  F0h/06h takes scan lines as they are, so the
   scaling - the VGA BIOS's own rule - is done here. */
void sys_cursor_lines( int first, int last )
{
    REGS regs;
    int start = first & 0x1F, end = last & 0x1F;

    if ( char_height > 8 && end < 8 ) {
        if ( end != start + 1 ) {
            start = (start + 1) * char_height / 8 - 1;
        } else {
            start = (end + 1) * char_height / 8 - 2;
        }
        end = (end + 1) * char_height / 8 - 1;
    }
    clear( &regs );
    regs.ecx = ((uint32_t)start << 8) | (uint32_t)end;
    call21( &regs, F0( 0x06 ) );
}

/* the editor's: the underline (6-7) for insert, the block (0-7) for
   overtype, or none */
void sys_cursor_qb( int kind )
{
    REGS regs;

    if ( kind == CUR_HIDE ) {
        clear( &regs );
        regs.ecx = 0x2000;
        call21( &regs, F0( 0x06 ) );
    } else if ( kind == CUR_BLOCK ) {
        sys_cursor_lines( 0, 7 );
    } else {
        sys_cursor_lines( 6, 7 );
    }
}

/* F0h AL=0Ch: a text mode (1 for 40 columns, 3 for 80), with the scan
   lines and the font for 25, 43 or 50 lines.  -> 1 if it was set */
int sys_text_mode( int mode, int lines )
{
    REGS regs;
    int scan = lines == 43 ? 2 : 3;     /* 350 lines for 43, else 400 */
    int rows, cols;

    clear( &regs );
    regs.ebx = (uint32_t)(mode & 0xFF) | ((uint32_t)scan << 8);
    regs.ecx = lines > 25 ? 1 : 0;      /* the 8x8 font */
    call21( &regs, F0( 0x0C ) );
    if ( CF( regs ) ) {
        return 0;
    }
    sys_screen_size( &rows, &cols );    /* the character height with it */
    return rows == lines;               /* 0: the adapter gave another size */
}

/* ------------------------------------------------------------------ */
/* graphics and the first megabyte                                     */
/* ------------------------------------------------------------------ */

int sys_video_palette_get( int first, int count, uint8_t *entries )
{
    REGS regs;

    clear( &regs );
    regs.ebx = 1;
    regs.ecx = (uint32_t)count;
    regs.edx = (uint32_t)first;
    regs.edi = (uint32_t)entries;
    call21( &regs, F1( 0x1F, 4 ) );
    return !CF( regs );
}

/* ------------------------------------------------------------------ */
/* the time                                                            */
/* ------------------------------------------------------------------ */

void sys_date( int *year, int *month, int *day )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0x2A00 );
    *year = (int)(regs.ecx & 0xFFFF);
    *month = (int)((regs.edx >> 8) & 0xFF);
    *day = (int)(regs.edx & 0xFF);
}

void sys_time( int *hour, int *minute, int *second, int *hundredth )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0x2C00 );
    *hour = (int)((regs.ecx >> 8) & 0xFF);
    *minute = (int)(regs.ecx & 0xFF);
    *second = (int)((regs.edx >> 8) & 0xFF);
    *hundredth = (int)(regs.edx & 0xFF);
}

/* 2Bh and 2Dh: AL = FFh for a date or time DOS will not take.  -> 0 */
int sys_set_date( int year, int month, int day )
{
    REGS regs;

    clear( &regs );
    regs.ecx = (uint32_t)year;
    regs.edx = ((uint32_t)month << 8) | (uint32_t)day;
    call21( &regs, 0x2B00 );
    return (regs.eax & 0xFF) == 0 ? 0 : ERR_FUNC;
}

int sys_set_time( int hour, int minute, int second )
{
    REGS regs;

    clear( &regs );
    regs.ecx = ((uint32_t)hour << 8) | (uint32_t)minute;
    regs.edx = (uint32_t)second << 8;
    call21( &regs, 0x2D00 );
    return (regs.eax & 0xFF) == 0 ? 0 : ERR_FUNC;
}

/* ------------------------------------------------------------------ */
/* files                                                               */
/* ------------------------------------------------------------------ */

/* an existing file: OPEN_READ, OPEN_WRITE or OPEN_RW */
int sys_open( const char *path, int mode, uint32_t *handle )
{
    int rc;

    if ( lfn_ok ) {
        rc = open_ext( path, (uint32_t)mode, 0x0001, handle );
        if ( rc >= 0 ) {
            return rc;
        }
    }
    return open_classic( path, 0x3D00 | (uint32_t)mode, handle );
}

/* 42h, the native form: the offset in ECX and the new position in EAX,
   32 bits each - not DOS's CX:DX and DX:AX */
static int seek( uint32_t handle, uint32_t how, uint32_t offset, uint32_t *pos )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    regs.ecx = offset;
    call21( &regs, 0x4200 | how );
    if ( CF( regs ) ) {
        return (int)AX( regs );
    }
    if ( pos != NULL ) {
        *pos = regs.eax;
    }
    return 0;
}

int sys_tell( uint32_t handle, uint32_t *pos )
{
    return seek( handle, 1, 0, pos );
}

/* the size, and the position put back where it was */
int sys_size_keep( uint32_t handle, uint32_t *size )
{
    uint32_t at;
    int rc = seek( handle, 1, 0, &at );

    if ( rc == 0 ) {
        rc = seek( handle, 2, 0, size );
    }
    if ( rc == 0 ) {
        rc = seek( handle, 0, at, NULL );
    }
    return rc;
}

/* a write of nothing ends the file where the position is */
int sys_truncate( uint32_t handle )
{
    static uint8_t nothing;             /* where the write of no bytes points */
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    regs.ecx = 0;
    regs.edx = (uint32_t)&nothing;
    call21( &regs, 0x4000 );
    return result( &regs );
}

/* 4406h: is a byte waiting to be read?  (a device: without waiting) */
int sys_input_ready( uint32_t handle )
{
    REGS regs;

    clear( &regs );
    regs.ebx = handle;
    call21( &regs, 0x4406 );
    return !CF( regs ) && (regs.eax & 0xFF) != 0;
}

/* 36h: clusters free x sectors a cluster x bytes a sector, kept below
   4G */
int sys_disk_free( int drv, uint32_t *bytes )
{
    REGS regs;
    uint32_t per_cluster, total;

    clear( &regs );
    regs.edx = (uint32_t)drv + 1;
    call21( &regs, 0x3600 );
    if ( AX( regs ) == 0xFFFF ) {
        *bytes = 0;
        return ERR_BADDRIVE;
    }
    per_cluster = AX( regs ) * (regs.ecx & 0xFFFF);
    total = regs.ebx & 0xFFFF;
    if ( per_cluster != 0 && total > 0xFFFFFFFFUL / per_cluster ) {
        *bytes = 0xFFFFFFFFUL;
    } else {
        *bytes = total * per_cluster;
    }
    return 0;
}
