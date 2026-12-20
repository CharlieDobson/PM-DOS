/*=====================================================================
 * DSPTEST.C - DSPTEST.COM: the screen's code page, from DISPLAY.SYS
 *             through MODE and CHCP to the characters on the screen.
 *
 * A 16-bit DOS program, as the programs that use a code page are.  It
 * checks what a person would check by looking: the characters an EGA
 * or VGA draws in a text mode are the ones in plane 2 of its memory,
 * and they are read back from there and compared with each page in
 * the font file.  In a graphics mode the BIOS draws text from the
 * table vector 43h points at, so that table is compared instead.
 *
 * WITHOUT DISPLAY.SYS (every RUNTESTS row): what MODE CON CP and CHCP
 * say when nothing on the system has code pages.
 *
 * WITH DISPLAY.SYS (RUNTESTS's display rows): MODE CON CP /STATUS,
 * CHCP to a page not yet prepared, a prepare of as many pages from the
 * file as DISPLAY.SYS has room for, a select, and the font in the card
 * after each of: the select, a mode set, 50 lines, 28 lines and back,
 * a graphics mode, CHCP in CMD.EXE and in COMMAND.COM, MODE's REFRESH.
 * It ends on code page 437, as the next test expects, and then parks
 * the kernel and runs itself on the DOS that Windows runs on (RMDOS):
 * CON there has to be the console and not DISPLAY.SYS, which is named
 * CON too, and DISPLAY.SYS loaded high has to be out of the vectors
 * that DOS starts with (DEVLOAD.INC dl_hifix).  What it finds goes
 * into C:\DSPTEST.RM and is copied into the output, as BLKTEST's.
 *
 * MODE and CHCP are run as programs, and what they print is in the
 * output with their errorlevels - CHCP's messages on standard error
 * too when COMMAND.COM runs it.  NOT CMD.EXE'S: a 32-bit program
 * started from a DOS program is given COPIES of its handles 0-2
 * (VDM.INC d32_swapin), and a standard error made the same file as
 * standard output would come back over that file's position.  So a
 * 32-bit program's standard error stays the screen here.
 *
 *   DSPTEST [font file]          C:\EGA.CPI if none is named
 *
 * Built:  wcl -zq -bt=com -mt (BUILD.CMD): a .COM, because the park
 *         starts only a .COM (PARK.INC, park_loadprog)
 *===================================================================*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dos.h>
#include <i86.h>
#include <conio.h>
#include <io.h>
#include <process.h>
#include <stdint.h>

#define FONT_MAX    16          /* the tallest character, in lines */
#define PLANE_LEN   8192        /* 256 characters, 32 bytes apart */
#define PAGES_MAX   16          /* pages read from the font file */
#define LINE_MAX    160         /* a command line run by run_line */
#define FILE_MAX    80          /* the font file's name, argv[1] */
#define SLOTS_MAX   6           /* places DISPLAY.SYS has, at most */
#define WORDS_MAX   12

static const char *cpi_name = "C:\\EGA.CPI";
static const char rm_name[] = "C:\\DSPTEST.RM";

/* From the heap, and only on the kernel's side: the park gives the
   program on RMDOS its image and 8K more (PARK.INC park_loadprog),
   and a .COM's startup asks for all of its uninitialized data. */
static uint8_t  *plane;                         /* plane 2, as read */
static uint8_t  *seen;                          /* the characters drawn */
static uint8_t  *font;                          /* one font from the file */
static uint8_t  *first16;                       /* the 8x16 at the start */
static int      have_first;
static uint16_t pages[PAGES_MAX];               /* the file's screen pages */
static int      page_count;

/* ------------------------------------------------------------------ */
/* the font file                                                       */
/* ------------------------------------------------------------------ */

static int file_read( FILE *file, uint32_t where, void *buf, unsigned len )
{
    return fseek( file, (long)where, SEEK_SET ) == 0 && fread( buf, 1, len, file ) == len;
}

/* With want 0: the screen pages in the file into pages[], and their
   count.  Otherwise: 1 when that page's font of that height is now in
   font[].  The file is the FONT format: a header, a count of entries
   chained by their offsets, and each page's fonts after its own small
   header. */
static int cpi_scan( uint16_t want, int height )
{
    FILE *file;
    uint8_t head[0x17];
    uint8_t entry[28];
    uint8_t info[6];
    uint8_t fhead[6];
    uint32_t where, fat;
    uint16_t count, fonts, chars;
    int i, j, found = 0;

    file = fopen( cpi_name, "rb" );
    if ( file == NULL ) {
        return 0;
    }
    if ( !file_read( file, 0, head, sizeof( head ) ) || head[0] != 0xFF
         || memcmp( head + 1, "FONT   ", 7 ) != 0 ) {
        fclose( file );
        return 0;
    }
    where = *(uint32_t *)( head + 0x13 );
    if ( !file_read( file, where, &count, 2 ) ) {
        fclose( file );
        return 0;
    }
    where += 2;
    if ( want == 0 ) {
        page_count = 0;
    }
    for ( i = 0; i < (int)count && i < PAGES_MAX && !found; i++ ) {
        if ( !file_read( file, where, entry, sizeof( entry ) ) ) {
            break;
        }
        if ( *(uint16_t *)( entry + 6 ) == 1 ) {         /* a screen's */
            if ( want == 0 ) {
                pages[page_count++] = *(uint16_t *)( entry + 16 );
            } else if ( *(uint16_t *)( entry + 16 ) == want ) {
                fat = *(uint32_t *)( entry + 24 );
                if ( !file_read( file, fat, info, sizeof( info ) ) ) {
                    break;
                }
                fonts = *(uint16_t *)( info + 2 );
                fat += sizeof( info );
                for ( j = 0; j < (int)fonts && j < 4; j++ ) {
                    if ( !file_read( file, fat, fhead, sizeof( fhead ) ) ) {
                        break;
                    }
                    chars = *(uint16_t *)( fhead + 4 );
                    if ( fhead[0] == height && fhead[1] == 8 && chars == 256 ) {
                        found = fread( font, 1, 256 * height, file ) == 256u * height;
                        break;
                    }
                    fat += sizeof( fhead ) + (uint32_t)chars * fhead[0];
                }
            }
        }
        where = *(uint32_t *)( entry + 2 );
    }
    fclose( file );
    return want == 0 ? page_count : found;
}

/* ------------------------------------------------------------------ */
/* what the card holds                                                 */
/* ------------------------------------------------------------------ */

static uint8_t reg_get( unsigned port, uint8_t index )
{
    outp( port, index );
    return (uint8_t)inp( port + 1 );
}

static void reg_set( unsigned port, uint8_t index, uint8_t value )
{
    outp( port, index );
    outp( port + 1, value );
}

/* Plane 2's first 8K - character block 0, the one on the screen - by
   way of the sequencer and the graphics controller, which are put back
   as they were. */
static void plane_read( void )
{
    uint8_t far *vram = (uint8_t far *)MK_FP( 0xA000, 0 );
    uint8_t seq2, seq4, gc4, gc5, gc6;
    unsigned i;

    _disable();
    seq2 = reg_get( 0x3C4, 2 );
    seq4 = reg_get( 0x3C4, 4 );
    gc4 = reg_get( 0x3CE, 4 );
    gc5 = reg_get( 0x3CE, 5 );
    gc6 = reg_get( 0x3CE, 6 );
    reg_set( 0x3C4, 2, 0x04 );          /* plane 2 */
    reg_set( 0x3C4, 4, 0x07 );          /* in order, not odd/even */
    reg_set( 0x3CE, 4, 0x02 );          /* read plane 2 */
    reg_set( 0x3CE, 5, 0x00 );
    reg_set( 0x3CE, 6, 0x04 );          /* at A000h, 64K */
    for ( i = 0; i < PLANE_LEN; i++ ) {
        plane[i] = vram[i];
    }
    reg_set( 0x3C4, 2, seq2 );
    reg_set( 0x3C4, 4, seq4 );
    reg_set( 0x3CE, 4, gc4 );
    reg_set( 0x3CE, 5, gc5 );
    reg_set( 0x3CE, 6, gc6 );
    _enable();
}

static int char_height( void )
{
    return *(uint16_t far *)MK_FP( 0x40, 0x85 );
}

/* Which of the file's pages has exactly the characters in seen[], of
   that height and from that one on: its number, or 0. */
static uint16_t page_of( int height, int from, int count )
{
    int i;

    for ( i = 0; i < page_count; i++ ) {
        if ( cpi_scan( pages[i], height )
             && memcmp( font + from * height, seen, count * height ) == 0 ) {
            return pages[i];
        }
    }
    return 0;
}

static void say_match( int height, int from, int count )
{
    uint16_t page = page_of( height, from, count );
    int first = height == 16 && have_first && memcmp( first16, seen, 256 * 16 ) == 0;

    if ( page != 0 && first ) {
        printf( "%u's, the same as at the start\n", page );
    } else if ( page != 0 ) {
        printf( "%u's\n", page );
    } else if ( first ) {
        printf( "the one it started with\n" );
    } else {
        printf( "none of the file's\n" );
    }
}

/* The characters on the screen now, in a text mode */
static void say_screen( const char *after )
{
    int height = char_height();
    int ch;

    if ( height < 8 || height > FONT_MAX ) {
        printf( "%s: characters %d lines high\n", after, height );
        return;
    }
    plane_read();
    for ( ch = 0; ch < 256; ch++ ) {
        memcpy( seen + ch * height, plane + ch * 32, height );
    }
    printf( "%s: %d lines, 8x%d font in the card: ", after,
            (int)*(uint8_t far *)MK_FP( 0x40, 0x84 ) + 1, height );
    say_match( height, 0, 256 );
}

/* The table a vector points at, count characters of height lines from
   character from */
static void say_vector( unsigned vec, int height, int from, int count )
{
    uint32_t far *ivt = (uint32_t far *)MK_FP( 0, 0 );
    uint8_t far *table = (uint8_t far *)MK_FP( (unsigned)( ivt[vec] >> 16 ), (unsigned)ivt[vec] );
    unsigned i;

    for ( i = 0; i < (unsigned)( count * height ); i++ ) {
        seen[i] = table[i];
    }
    printf( "  vector %02Xh, 8x%d, characters %d-%d: ", vec, height, from, from + count - 1 );
    say_match( height, from, count );
}

static void set_mode( uint8_t mode )
{
    union REGS regs;

    regs.x.ax = mode;
    int86( 0x10, &regs, &regs );
}

static void load_rom( uint8_t function )
{
    union REGS regs;

    regs.x.ax = 0x1100 | function;
    regs.x.bx = 0;
    int86( 0x10, &regs, &regs );
}

/* ------------------------------------------------------------------ */
/* DOS and the code page device                                        */
/* ------------------------------------------------------------------ */

static unsigned ext_error( void )
{
    union REGS regs;

    regs.x.ax = 0x5900;
    regs.x.bx = 0;
    intdos( &regs, &regs );
    return regs.x.ax;
}

/* 440Ch on CON, category 3: the block's words after the call, or CF
   and the extended error */
static int con_ioctl( uint8_t function, uint16_t *block )
{
    union REGS regs;
    struct SREGS sregs;
    static char con[] = "CON";
    int handle, failed;

    segread( &sregs );
    regs.x.ax = 0x3D00;
    regs.x.dx = (unsigned)con;
    intdosx( &regs, &regs, &sregs );
    if ( regs.x.cflag ) {
        printf( "  CON would not open: %u\n", regs.x.ax );
        return 1;
    }
    handle = regs.x.ax;
    regs.x.ax = 0x440C;
    regs.x.bx = handle;
    regs.x.cx = 0x0300 | function;
    regs.x.dx = (unsigned)block;
    intdosx( &regs, &regs, &sregs );
    failed = regs.x.cflag;
    if ( failed ) {
        printf( "  440Ch %02Xh: refused, error %u\n", function, ext_error() );
    }
    regs.x.ax = 0x3E00;
    regs.x.bx = handle;
    intdos( &regs, &regs );
    return failed;
}

/* 6Ah and 6Bh: the page on the screen and the pages there are */
static void say_pages( void )
{
    uint16_t block[24];
    int i, words;

    block[0] = 2;
    block[1] = 0x5555;
    if ( !con_ioctl( 0x6A, block ) ) {
        printf( "  440Ch 6Ah: code page %u on the screen\n", block[1] );
    }
    memset( block, 0x55, sizeof( block ) );
    block[0] = sizeof( block ) - 2;
    if ( !con_ioctl( 0x6B, block ) ) {
        /* the first word is the length of the rest, in bytes */
        words = 1 + block[0] / 2;
        if ( words > 24 ) {
            words = 24;
        }
        printf( "  440Ch 6Bh:" );
        for ( i = 0; i < words; i++ ) {
            printf( " %u", block[i] );
        }
        printf( "\n" );
    }
}

/* the number of places for pages DISPLAY.SYS has (6Bh), and its
   hardware page in *hardware, 0 if none */
static int slots_of( uint16_t *hardware )
{
    uint16_t block[24];

    memset( block, 0, sizeof( block ) );
    block[0] = sizeof( block ) - 2;
    *hardware = 0;
    if ( con_ioctl( 0x6B, block ) || block[1] > 4 ) {
        return 0;
    }
    if ( block[1] > 0 ) {
        *hardware = block[2];
    }
    return block[2 + block[1]];
}

static void say_dos_page( void )
{
    union REGS regs;

    regs.x.ax = 0x6601;
    intdos( &regs, &regs );
    printf( "  66h: DOS's code page %u, at the start %u\n", regs.x.bx, regs.x.dx );
}

/* One command line run as a program, its errorlevel after it.  With
   merge, a DOS program's standard error goes into the output too. */
static void run_line( const char *line, int merge )
{
    char copy[LINE_MAX];
    char *words[WORDS_MAX + 1];
    char *word;
    int count = 0, code, saved = -1;

    printf( "> %s\n", line );
    fflush( stdout );
    if ( strlen( line ) >= sizeof( copy ) ) {
        printf( "  too long\n" );
        return;
    }
    strcpy( copy, line );
    for ( word = strtok( copy, " " ); word != NULL && count < WORDS_MAX; word = strtok( NULL, " " ) ) {
        words[count++] = word;
    }
    words[count] = NULL;
    if ( count == 0 ) {
        return;
    }
    if ( merge ) {
        saved = dup( 2 );
        if ( saved < 0 ) {
            printf( "  standard error not merged: no free handle\n" );
        } else {
            dup2( 1, 2 );
        }
    }
    code = spawnvp( P_WAIT, words[0], (const char * const *)words );
    if ( saved >= 0 ) {
        dup2( saved, 2 );
        close( saved );
    }
    if ( code < 0 ) {
        printf( "  %s would not run\n", words[0] );
    } else {
        printf( "  errorlevel %d\n", code );
    }
}

/* ------------------------------------------------------------------ */
/* the DOS under Windows                                               */
/* ------------------------------------------------------------------ */

/* 21h AX=F100h: the kernel answers with its version, RMDOS not */
static int on_rmdos( void )
{
    union REGS regs;

    regs.x.ax = 0xF100;
    regs.x.bx = 0;
    intdos( &regs, &regs );
    return regs.x.bx == 0;
}

/* A line into the report, by 40h: on RMDOS there is no heap to
   speak of for stdio's buffers */
static void rm_say( int out, const char *text )
{
    union REGS regs;
    struct SREGS sregs;

    segread( &sregs );
    regs.x.ax = 0x4000;
    regs.x.bx = out;
    regs.x.cx = strlen( text );
    regs.x.dx = (unsigned)text;
    intdosx( &regs, &regs, &sregs );
}

static void rm_close( int handle )
{
    union REGS regs;

    regs.x.ax = 0x3E00;
    regs.x.bx = handle;
    intdos( &regs, &regs );
}

/* On RMDOS: what CON and INT 2Fh are there, into C:\DSPTEST.RM.
   1 if the report could not be written. */
static int rm_side( void )
{
    static char con[] = "CON";
    static char hello[] = "DSPTEST: CON on the DOS under Windows\r\n";
    union REGS regs;
    struct SREGS sregs;
    uint16_t block[2];
    char line[80];
    int handle, out;

    segread( &sregs );
    regs.x.ax = 0x3C00;
    regs.x.cx = 0;
    regs.x.dx = (unsigned)rm_name;
    intdosx( &regs, &regs, &sregs );
    if ( regs.x.cflag ) {
        return 1;
    }
    out = regs.x.ax;
    regs.x.ax = 0xAD00;
    regs.x.bx = 0;
    int86( 0x2F, &regs, &regs );
    sprintf( line, "  INT 2Fh AD00h: %s\r\n", regs.h.al == 0xFF ? "answered" : "not answered" );
    rm_say( out, line );
    regs.x.ax = 0x3D02;
    regs.x.dx = (unsigned)con;
    intdosx( &regs, &regs, &sregs );
    if ( regs.x.cflag ) {
        sprintf( line, "  CON would not open: %u\r\n", regs.x.ax );
        rm_say( out, line );
        rm_close( out );
        return 0;
    }
    handle = regs.x.ax;
    regs.x.ax = 0x4400;
    regs.x.bx = handle;
    intdos( &regs, &regs );
    sprintf( line, "  CON: device information %04Xh (%s)\r\n", regs.x.dx,
             ( regs.x.dx & 0x83 ) == 0x83 ? "the console" : "not the console" );
    rm_say( out, line );
    regs.x.ax = 0x4000;
    regs.x.bx = handle;
    regs.x.cx = sizeof( hello ) - 1;
    regs.x.dx = (unsigned)hello;
    intdosx( &regs, &regs, &sregs );
    sprintf( line, "  a line written to CON: %u of %u bytes\r\n", regs.x.cflag ? 0 : regs.x.ax, sizeof( hello ) - 1 );
    rm_say( out, line );
    block[0] = 2;
    block[1] = 0x5555;
    regs.x.ax = 0x440C;
    regs.x.bx = handle;
    regs.x.cx = 0x036A;
    regs.x.dx = (unsigned)block;
    intdosx( &regs, &regs, &sregs );
    if ( regs.x.cflag ) {
        sprintf( line, "  440Ch 6Ah on CON: refused, %u\r\n", regs.x.ax );
    } else {
        sprintf( line, "  440Ch 6Ah on CON: code page %u\r\n", block[1] );
    }
    rm_say( out, line );
    rm_close( handle );
    rm_close( out );
    return 0;
}

/* On the kernel: park with this program's path, then its report */
static void park_check( const char *self )
{
    union REGS regs;
    struct SREGS sregs;
    char text[100];
    FILE *report;

    printf( "Parked, on the DOS under Windows:\n" );
    fflush( stdout );
    segread( &sregs );
    regs.x.ax = 0xF10B;
    regs.x.dx = (unsigned)self;
    intdosx( &regs, &regs, &sregs );
    if ( regs.x.cflag ) {
        printf( "  the kernel would not park: %u\n", regs.x.ax );
        return;
    }
    report = fopen( rm_name, "r" );
    if ( report == NULL ) {
        printf( "  no report, exit code %u\n", regs.h.al );
        return;
    }
    while ( fgets( text, sizeof( text ), report ) != NULL ) {
        fputs( text, stdout );
    }
    fclose( report );
    remove( rm_name );
    printf( "  exit code %u\n", regs.h.al );
}

/* ------------------------------------------------------------------ */

static void without_driver( void )
{
    printf( "No code page driver: INT 2Fh AD00h not answered\n" );
    say_pages();
    run_line( "MODE.EXE CON CP /STATUS", 0 );
    run_line( "MODE.EXE CON CP SEL=850", 0 );
    run_line( "CMD.EXE /C CHCP 850", 0 );
    say_dos_page();
    run_line( "COMMAND.COM /C CHCP 437", 1 );
    say_dos_page();
}

static void with_driver( const char *self )
{
    char line[LINE_MAX];
    uint16_t hardware, page;
    int slots, i, prepared = 0;

    slots = slots_of( &hardware );
    if ( slots > SLOTS_MAX ) {
        slots = SLOTS_MAX;
    }
    printf( "DISPLAY.SYS: %d places for pages, hardware page %u\n", slots, hardware );
    if ( cpi_scan( 0, 0 ) == 0 ) {
        printf( "%s: not a font file this can read\n", cpi_name );
        return;
    }
    printf( "%s: pages", cpi_name );
    for ( i = 0; i < page_count; i++ ) {
        printf( " %u", pages[i] );
    }
    printf( "\n" );

    set_mode( 0x03 );
    say_screen( "At the start" );
    plane_read();
    for ( i = 0; i < 256; i++ ) {
        memcpy( first16 + i * 16, plane + i * 32, 16 );
    }
    have_first = char_height() == 16;
    say_pages();
    run_line( "MODE.EXE CON CP /STATUS", 0 );

    /* DOS's page changes; the screen's cannot */
    run_line( "COMMAND.COM /C CHCP 850", 1 );
    say_dos_page();
    say_pages();
    run_line( "CMD.EXE /C CHCP 437", 0 );
    say_dos_page();

    /* as many of the file's pages as there are places: 850 and 865,
       which the steps below select, then the rest in the file's order,
       the hardware page left out */
    strcpy( line, "MODE.EXE CON CP PREP=((" );
    for ( i = -2; i < page_count && prepared < slots; i++ ) {
        page = i == -2 ? 850 : i == -1 ? 865 : pages[i];
        if ( page == hardware || ( i >= 0 && ( page == 850 || page == 865 ) ) ) {
            continue;
        }
        sprintf( line + strlen( line ), "%s%u", prepared > 0 ? "," : "", page );
        prepared++;
    }
    sprintf( line + strlen( line ), ") %s)", cpi_name );
    run_line( line, 0 );
    say_pages();

    run_line( "MODE.EXE CON CP SEL=850", 0 );
    say_pages();
    say_screen( "After the select" );
    set_mode( 0x03 );
    say_screen( "After INT 10h mode 3" );
    run_line( "MODE.EXE CON LINES=50", 0 );
    say_screen( "After LINES=50" );
    run_line( "MODE.EXE CON LINES=25", 0 );
    say_screen( "After LINES=25" );
    load_rom( 0x11 );
    say_screen( "After INT 10h 1111h" );
    load_rom( 0x14 );
    say_screen( "After INT 10h 1114h" );
    set_mode( 0x12 );
    printf( "In mode 12h:\n" );
    say_vector( 0x43, 16, 0, 256 );
    set_mode( 0x13 );
    printf( "In mode 13h:\n" );
    say_vector( 0x43, 8, 0, 256 );
    say_vector( 0x1F, 8, 128, 128 );
    set_mode( 0x03 );
    say_screen( "After mode 3" );

    /* CHCP tells the screen, from either shell */
    run_line( "CMD.EXE /C CHCP 437", 0 );
    say_dos_page();
    say_screen( "After CHCP 437" );
    run_line( "COMMAND.COM /C CHCP 850", 1 );
    say_dos_page();
    say_screen( "After CHCP 850" );
    run_line( "MODE.EXE CON CP SEL=865", 0 );
    say_screen( "After SEL=865" );
    say_dos_page();
    run_line( "MODE.EXE CON CP REFRESH", 0 );
    say_screen( "After REFRESH" );
    run_line( "MODE.EXE CON CP /STATUS", 0 );

    /* back as the next test expects it */
    run_line( "CMD.EXE /C CHCP 437", 0 );
    say_dos_page();
    set_mode( 0x03 );
    say_screen( "At the end" );
    park_check( self );
}

/* Everything on the kernel's side; self is this program's path */
static int run_tests( const char *self )
{
    union REGS regs;

    printf( "DSPTEST: the screen's code page\n" );
    regs.x.ax = 0xAD00;
    regs.x.bx = 0;
    int86( 0x2F, &regs, &regs );
    if ( regs.h.al != 0xFF ) {
        without_driver();
    } else {
        printf( "INT 2Fh AD00h: AL=FFh, version %04Xh\n", regs.x.bx );
        with_driver( self );
    }
    fflush( stdout );
    return 0;
}

int main( int argc, char *argv[] )
{
    int code;

    if ( on_rmdos() ) {
        return rm_side();
    }
    if ( argc > 1 ) {
        if ( strlen( argv[1] ) > FILE_MAX ) {
            printf( "DSPTEST: the font file's name is too long\n" );
            return 1;
        }
        cpi_name = argv[1];
    }
    plane = malloc( PLANE_LEN );
    seen = malloc( 256 * FONT_MAX );
    font = malloc( 256 * FONT_MAX );
    first16 = malloc( 256 * 16 );
    if ( plane == NULL || seen == NULL || font == NULL || first16 == NULL ) {
        printf( "DSPTEST: not enough memory\n" );
        code = 1;
    } else {
        code = run_tests( argv[0] );
    }
    free( first16 );
    free( font );
    free( seen );
    free( plane );
    return code;
}

