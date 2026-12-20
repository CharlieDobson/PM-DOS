/*=====================================================================
 * STDSHR.C - STDSHR.COM: a DOS program's standard handles, and a
 *            32-bit program it starts.
 *
 * In DOS two handles on one open file are one file: one position, one
 * size.  A DOS program that makes standard error its standard output
 * (46h) and then runs a program gets what that program writes through
 * 1 and 2 in the order it was written, and a child's handles are its
 * parent's open files, so what the child moves the parent finds moved.
 * This checks that for a 32-bit program a DOS program starts,
 * STDSHR32.EXE (TOOLS\STDSHR32.ASM), which takes a script in its tail
 * and works on its handles 0-2 - the words are listed there.
 *
 *   STDSHR              the child is STDSHR32.EXE, from beside this
 *                       program
 *   STDSHR /D           the child is this program, as /C: a DOS
 *                       program, as on MS-DOS.  Everything but the
 *                       first line is the same as STDSHR's
 *   STDSHR /C words     the child: the words, as STDSHR32's
 *
 * Each case puts this program's handles on files as it says, runs the
 * child with the script, and prints the child's exit code (the calls
 * that failed) and where the handles are then - how far they moved,
 * for a handle on this program's own output.  It writes P2 through 2
 * and P1 through 1 itself, puts its handles back, and prints the files
 * with each CR LF as "|".  The files are SHR1.TXT to SHR3.TXT in the
 * current directory, deleted at the end.
 *
 * Built:  wcl -zq -bt=com -mt (BUILD.CMD)
 *===================================================================*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dos.h>
#include <process.h>
#include <stdint.h>

#define LINE_MAX    160         /* a script with its programs' paths */
#define WORDS_MAX   24          /* words in one script, the program's too */
#define SELF_MAX    80          /* this program's path, argv[0] */
#define FILES_MAX   3
#define SHOW_MAX    80          /* bytes of a file shown */

#define ON_NONE     0           /* a handle as it is */
#define ON_SAME     1           /* on what the handle below it is */
#define ON_F1       2           /* on SHR1.TXT, read and write */
#define ON_F2       3           /* on SHR2.TXT, read and write */
#define ON_F2RO     4           /* on SHR2.TXT, read only */
#define ON_F3       5           /* on SHR3.TXT, read and write */

static const char *file_names[FILES_MAX] = { "SHR1.TXT", "SHR2.TXT", "SHR3.TXT" };
static const char two_halves[] = "ABCDEFGH\r\n";    /* SHR2.TXT, at first */

struct case_def {
    const char  *title;
    uint8_t     on[3];          /* where 0, 1 and 2 are put: ON_* */
    const char  *script;        /* %3: the 32-bit program, %6: this */
};

static const struct case_def cases[] = {
    { "1 and 2 on one file", { ON_NONE, ON_F1, ON_SAME }, "1a 2b 1c 2d" },
    { "1 and 2 on this output", { ON_NONE, ON_NONE, ON_SAME }, "1a 2b 1c 2d" },
    { "0 and 1 on one file, read and write", { ON_F2, ON_SAME, ON_NONE }, "R 1x" },
    { "0 on one file, 1 on another", { ON_F2RO, ON_F1, ON_NONE }, "R R" },
    { "1 and 2 on one file, both closed by the child", { ON_NONE, ON_F1, ON_SAME }, "1a C1 2b C2" },
    { "1 and 2 on one file, 1 put on NUL and back", { ON_NONE, ON_F1, ON_SAME }, "1a P 2b 1c" },
    { "1 and 2 on two files, the child's 2 made its 1", { ON_NONE, ON_F1, ON_F3 }, "1a 2b D 2c Od" },
    { "1 and 2 on one file, the child's 1 left on NUL", { ON_NONE, ON_F1, ON_SAME }, "1a L 1x 2y" },
    { "1 and 2 on one file, through a DOS program and a 32-bit one",
      { ON_NONE, ON_F1, ON_SAME }, "1a 2b !Og !2h X %6 1c !2f X %3 1d 2e" }
};
#define CASE_COUNT  ( sizeof( cases ) / sizeof( cases[0] ) )

static char self_c[SELF_MAX + 4];       /* this program, and " /C" */
static char child32[SELF_MAX];          /* STDSHR32.EXE, beside it */
static int  as_dos;                     /* /D: the child is this one */
static int  fails;                      /* /C: calls that failed */

/* ------------------------------------------------------------------ */
/* DOS calls, as they are: no C library between this and the handles  */
/* ------------------------------------------------------------------ */

/* The call in regs; -1 if it set the carry, else AX */
static int dos_call( union REGS *regs )
{
    intdos( regs, regs );
    if ( regs->x.cflag ) {
        return -1;
    }
    return regs->x.ax;
}

static int h_create( const char *name )
{
    union REGS regs;

    regs.x.ax = 0x3C00;
    regs.x.cx = 0;
    regs.x.dx = (unsigned)name;
    return dos_call( &regs );
}

static int h_open( const char *name, int mode )
{
    union REGS regs;

    regs.h.ah = 0x3D;
    regs.h.al = (uint8_t)mode;
    regs.x.dx = (unsigned)name;
    return dos_call( &regs );
}

static int h_close( int handle )
{
    union REGS regs;

    regs.h.ah = 0x3E;
    regs.x.bx = handle;
    return dos_call( &regs );
}

static int h_read( int handle, void *buf, unsigned len )
{
    union REGS regs;

    regs.h.ah = 0x3F;
    regs.x.bx = handle;
    regs.x.cx = len;
    regs.x.dx = (unsigned)buf;
    return dos_call( &regs );
}

/* 40h; -1 unless every byte was written */
static int h_write( int handle, const void *buf, unsigned len )
{
    union REGS regs;

    regs.h.ah = 0x40;
    regs.x.bx = handle;
    regs.x.cx = len;
    regs.x.dx = (unsigned)buf;
    if ( dos_call( &regs ) != (int)len ) {
        return -1;
    }
    return (int)len;
}

/* 4201h with no move: where the handle is, or -1 */
static long h_where( int handle )
{
    union REGS regs;

    regs.x.ax = 0x4201;
    regs.x.bx = handle;
    regs.x.cx = 0;
    regs.x.dx = 0;
    if ( dos_call( &regs ) < 0 ) {
        return -1L;
    }
    return ( (long)regs.x.dx << 16 ) | regs.x.ax;
}

static int h_dup( int handle )
{
    union REGS regs;

    regs.h.ah = 0x45;
    regs.x.bx = handle;
    return dos_call( &regs );
}

static int h_dup2( int handle, int target )
{
    union REGS regs;

    regs.h.ah = 0x46;
    regs.x.bx = handle;
    regs.x.cx = target;
    return dos_call( &regs );
}

static void h_delete( const char *name )
{
    union REGS regs;

    regs.h.ah = 0x41;
    regs.x.dx = (unsigned)name;
    dos_call( &regs );
}

/* ------------------------------------------------------------------ */
/* the child: STDSHR /C words                                          */
/* ------------------------------------------------------------------ */

static void tally( int result )
{
    if ( result < 0 ) {
        fails++;
    }
}

/* text and CR LF through a handle, one 40h */
static void put_line( int handle, const char *text )
{
    char line[LINE_MAX];
    size_t len = strlen( text );

    if ( len + 2 > sizeof( line ) ) {
        fails++;
        return;
    }
    memcpy( line, text, len );
    line[len] = '\r';
    line[len + 1] = '\n';
    tally( h_write( handle, line, (unsigned)len + 2 ) );
}

/* text and CR LF through 02h */
static void put_chars( const char *text )
{
    union REGS regs;

    for ( ; *text != '\0'; text++ ) {
        regs.h.ah = 0x02;
        regs.h.dl = (uint8_t)*text;
        intdos( &regs, &regs );
    }
    regs.h.ah = 0x02;
    regs.h.dl = '\r';
    intdos( &regs, &regs );
    regs.h.ah = 0x02;
    regs.h.dl = '\n';
    intdos( &regs, &regs );
}

/* R: four bytes through 0, written through 1 between brackets */
static void read_four( void )
{
    char buf[9];

    strcpy( buf, "[....]\r\n" );
    if ( h_read( 0, buf + 1, 4 ) < 0 ) {
        fails++;
        return;
    }
    tally( h_write( 1, buf, 8 ) );
}

/* P: 1 kept, put on NUL, written through, and put back */
static void park_one( void )
{
    int kept, nul;

    kept = h_dup( 1 );
    if ( kept < 0 ) {
        fails++;
        return;
    }
    nul = h_open( "NUL", 1 );
    tally( nul );
    if ( nul >= 0 ) {
        tally( h_dup2( nul, 1 ) );
        put_line( 1, "lost" );
        tally( h_close( nul ) );
    }
    tally( h_dup2( kept, 1 ) );
    tally( h_close( kept ) );
}

/* L: 1 put on NUL, and left there */
static void leave_one( void )
{
    int nul;

    nul = h_open( "NUL", 1 );
    if ( nul < 0 ) {
        fails++;
        return;
    }
    tally( h_dup2( nul, 1 ) );
    tally( h_close( nul ) );
}

static void one_word( const char *word )
{
    char first = word[0];

    if ( first >= 'a' && first <= 'z' ) {
        first = (char)( first - 'a' + 'A' );
    }
    if ( first == '1' || first == '2' ) {
        put_line( first - '0', word + 1 );
    } else if ( first == 'O' ) {
        put_chars( word + 1 );
    } else if ( first == 'C' && word[1] >= '0' && word[1] <= '2' && word[2] == '\0' ) {
        tally( h_close( word[1] - '0' ) );
    } else if ( first == 'R' && word[1] == '\0' ) {
        read_four();
    } else if ( first == 'D' && word[1] == '\0' ) {
        tally( h_dup2( 1, 2 ) );
    } else if ( first == 'P' && word[1] == '\0' ) {
        park_one();
    } else if ( first == 'L' && word[1] == '\0' ) {
        leave_one();
    } else {
        fails++;
    }
}

static int is_x( const char *word )
{
    return ( word[0] == 'X' || word[0] == 'x' ) && word[1] == '\0';
}

/* argv[2] on are the words; X's program is run with the words after
   it, and the ones marked ! before it are done once it has ended */
static void child( int argc, char **argv )
{
    int i, code;
    int x_at = argc;

    for ( i = 2; i < argc; i++ ) {
        if ( is_x( argv[i] ) ) {
            x_at = i;
            break;
        }
        if ( argv[i][0] != '!' ) {
            one_word( argv[i] );
        }
    }
    if ( x_at < argc ) {
        if ( x_at + 1 >= argc ) {
            fails++;
        } else {
            code = spawnv( P_WAIT, argv[x_at + 1], (const char * const *)( argv + x_at + 1 ) );
            if ( code < 0 ) {
                fails++;
            } else {
                fails += code;
            }
        }
        for ( i = 2; i < x_at; i++ ) {
            if ( argv[i][0] == '!' ) {
                one_word( argv[i] + 1 );
            }
        }
    }
    exit( fails );
}

/* ------------------------------------------------------------------ */
/* the cases                                                           */
/* ------------------------------------------------------------------ */

/* The child's command line from the script, the program first, %3
   and %6 made programs, and cut into words for spawnv.  0 if it is
   too long. */
static int make_words( const char *script, char *buf, char **words )
{
    char line[LINE_MAX];
    const char *from;
    const char *with;
    char *word;
    size_t len = 0, add;
    int count = 0;

    if ( strlen( script ) + 4 > sizeof( line ) ) {
        return 0;
    }
    strcpy( line, "%3 " );
    strcat( line, script );
    for ( from = line; *from != '\0'; from++ ) {
        with = NULL;
        if ( from[0] == '%' && from[1] == '6' ) {
            with = self_c;
        } else if ( from[0] == '%' && from[1] == '3' ) {
            with = as_dos ? self_c : child32;
        }
        add = with == NULL ? 1 : strlen( with );
        if ( len + add >= LINE_MAX ) {
            return 0;
        }
        if ( with == NULL ) {
            buf[len] = *from;
        } else {
            memcpy( buf + len, with, add );
            from++;
        }
        len += add;
    }
    buf[len] = '\0';
    for ( word = strtok( buf, " " ); word != NULL; word = strtok( NULL, " " ) ) {
        if ( count == WORDS_MAX ) {
            return 0;
        }
        words[count++] = word;
    }
    words[count] = NULL;
    return count;
}

/* A file as it is now: its bytes, CR LF as "|", others as they are
   if they print and "?" if they do not */
static void show_file( const char *name )
{
    uint8_t buf[SHOW_MAX];
    int handle, got, i;

    handle = h_open( name, 0 );
    if ( handle < 0 ) {
        printf( "  %s: will not open\n", name );
        return;
    }
    got = h_read( handle, buf, sizeof( buf ) );
    h_close( handle );
    printf( "  %s: ", name );
    for ( i = 0; i < got; i++ ) {
        if ( buf[i] == '\r' && i + 1 < got && buf[i + 1] == '\n' ) {
            putchar( '|' );
            i++;
        } else if ( buf[i] >= ' ' && buf[i] < 0x7F ) {
            putchar( buf[i] );
        } else {
            putchar( '?' );
        }
    }
    if ( got == SHOW_MAX ) {
        printf( "..." );
    }
    putchar( '\n' );
}

/* the file a handle is put on, or -1: ON_SAME goes down to the
   handle below */
static int file_of( const struct case_def *def, int handle )
{
    while ( handle > 0 && def->on[handle] == ON_SAME ) {
        handle--;
    }
    switch ( def->on[handle] ) {
    case ON_F1:
        return 0;
    case ON_F2:
    case ON_F2RO:
        return 1;
    case ON_F3:
        return 2;
    }
    return -1;
}

/* a handle the case puts somewhere, or puts another on */
static int in_case( const struct case_def *def, int handle )
{
    return def->on[handle] != ON_NONE || ( handle < 2 && def->on[handle + 1] == ON_SAME );
}

/* a file the case puts a handle on */
static int file_used( const struct case_def *def, int which )
{
    int i;

    for ( i = 0; i < 3; i++ ) {
        if ( file_of( def, i ) == which ) {
            return 1;
        }
    }
    return 0;
}

/* the files a case opened, closed; opened[] made -1 */
static void close_files( int *opened )
{
    int i;

    for ( i = 0; i < FILES_MAX; i++ ) {
        if ( opened[i] >= 0 ) {
            h_close( opened[i] );
            opened[i] = -1;
        }
    }
}

static void run_case( int number, const struct case_def *def )
{
    char buf[LINE_MAX];
    char *words[WORDS_MAX + 1];
    int opened[FILES_MAX];
    int saved[3];
    long before[3], after[3];
    int handle, i, which, code;

    printf( "%d. %s: %s\n", number, def->title, def->script );
    if ( make_words( def->script, buf, words ) == 0 ) {
        printf( "  too long\n" );
        return;
    }
    for ( i = 0; i < FILES_MAX; i++ ) {
        opened[i] = -1;
    }
    for ( i = 0; i < 3; i++ ) {
        which = file_of( def, i );
        if ( which < 0 || opened[which] >= 0 ) {
            continue;
        }
        handle = h_create( file_names[which] );
        if ( handle >= 0 ) {
            if ( which == 1 ) {
                h_write( handle, two_halves, sizeof( two_halves ) - 1 );
            }
            h_close( handle );
            opened[which] = h_open( file_names[which], def->on[i] == ON_F2RO ? 0 : 2 );
        }
        if ( opened[which] < 0 ) {
            printf( "  %s will not open\n", file_names[which] );
            close_files( opened );
            for ( i = 0; i < FILES_MAX; i++ ) {
                h_delete( file_names[i] );
            }
            return;
        }
    }
    fflush( stdout );

    /* this program's handles where the case says */
    for ( i = 0; i < 3; i++ ) {
        saved[i] = -1;
        if ( def->on[i] == ON_NONE ) {
            continue;
        }
        saved[i] = h_dup( i );
        if ( def->on[i] == ON_SAME ) {
            h_dup2( i - 1, i );
        } else {
            h_dup2( opened[file_of( def, i )], i );
        }
    }
    for ( i = 0; i < 3; i++ ) {
        before[i] = h_where( i );
    }

    code = spawnv( P_WAIT, words[0], (const char * const *)words );

    for ( i = 0; i < 3; i++ ) {
        after[i] = h_where( i );
    }
    if ( in_case( def, 2 ) ) {
        h_write( 2, "P2\r\n", 4 );
    }
    if ( in_case( def, 1 ) ) {
        h_write( 1, "P1\r\n", 4 );
    }
    for ( i = 0; i < 3; i++ ) {
        if ( saved[i] >= 0 ) {
            h_dup2( saved[i], i );
            h_close( saved[i] );
        }
    }
    close_files( opened );

    if ( code < 0 ) {
        printf( "  %s would not run", words[0] );
    } else {
        printf( "  exit %d", code );
    }
    for ( i = 0; i < 3; i++ ) {
        if ( !in_case( def, i ) ) {
            continue;
        }
        if ( file_of( def, i ) < 0 ) {
            printf( "; %d moved %ld", i, after[i] - before[i] );
        } else {
            printf( "; %d at %ld", i, after[i] );
        }
    }
    printf( "\n" );
    for ( i = 0; i < FILES_MAX; i++ ) {
        if ( file_used( def, i ) ) {
            show_file( file_names[i] );
            h_delete( file_names[i] );
        }
    }
}

int main( int argc, char **argv )
{
    char *slash;
    unsigned i;

    if ( argc >= 2 && ( argv[1][0] == '/' || argv[1][0] == '-' ) && ( argv[1][1] == 'C' || argv[1][1] == 'c' ) ) {
        child( argc, argv );
    }
    as_dos = argc >= 2 && ( argv[1][0] == '/' || argv[1][0] == '-' ) && ( argv[1][1] == 'D' || argv[1][1] == 'd' );
    if ( strlen( argv[0] ) + sizeof( "STDSHR32.EXE" ) > sizeof( child32 ) ) {
        printf( "STDSHR: the path to this program is too long\n" );
        return 1;
    }
    strcpy( self_c, argv[0] );
    strcat( self_c, " /C" );
    strcpy( child32, argv[0] );
    slash = strrchr( child32, '\\' );
    strcpy( slash == NULL ? child32 : slash + 1, "STDSHR32.EXE" );

    if ( as_dos ) {
        printf( "STDSHR /D - a DOS program's standard handles, and a DOS program it starts\n\n" );
    } else {
        printf( "STDSHR - a DOS program's standard handles, and a 32-bit program it starts\n\n" );
    }
    for ( i = 0; i < CASE_COUNT; i++ ) {
        run_case( i + 1, &cases[i] );
    }
    return 0;
}
