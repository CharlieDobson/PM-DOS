/*
 * MAIN.C - XCOPY: the command line, what the source and the destination
 * are, and the end.
 *
 *   XCOPY source [destination] [/A | /M] [/D[:date]] [/P] [/S [/E]] [/V]
 *         [/W] [/C] [/I] [/Q] [/F] [/L] [/H] [/R] [/T] [/U] [/K] [/N]
 *         [/Y | /-Y]
 *
 * WINDOWS 98's XCOPY32 IS THE MODEL - the one that keeps long names -
 * and not the real-mode XCOPY in front of it, which shows 8.3 names.
 * So: names as they are on the disk, every switch it has, its messages
 * and its questions, and DOS's errorlevels (0 copied, 1 nothing found,
 * 2 ^C, 4 could not start or out of space, 5 a read or write failed) -
 * and one more of its own, 6: a source directory too large to list in
 * memory.  Where MS-DOS 6.22's XCOPY says the same things another way -
 * the "Reading source file(s)..." line, how a question is asked and
 * answered, the reason it stops on standard error with the count after
 * it - this one says them the 6.22 way (AFTER-REVIEW item 61 SD19,
 * SD36).
 *
 * THE DESTINATION IS WORKED OUT BEFORE ANYTHING IS COPIED, and it is
 * one of four things.  A directory, if it is one, ends in a backslash,
 * or /I says so for a multi-file copy.  A file name, if a file of that
 * name exists.  A template, if its last element has wildcards - each
 * copy is renamed through it, as COPY renames.  Otherwise XCOPY asks
 * "file or directory?", which is DOS's question and DOS's answer to not
 * knowing.  A file name is a template with no wildcards in it.
 */
#include "xcopy.h"

OPTIONS opt;
JOB     job;

static char params[2][PATH_MAX];
static int  nparams;
static int  old_verify = -1;
static int  multi;              /* more than one file is being copied */

extern uint8_t in_prompt;       /* DOSINT.ASM: ^C ends the program now */

void quit( int code )
{
    if ( old_verify >= 0 ) {
        sys_set_verify( old_verify );
    }
    sys_exit( code );
}

/* The reason XCOPY stops before it copies anything: on standard error,
   and the count after it on standard output, as MS-DOS 6.22's XCOPY
   ends (measured 2026-12-24, SH61 m622X6 E1-EB; AFTER-REVIEW item 61
   SD36).  The reason alone was written, on standard output, until then. */
void fatal( const char *tmpl, const char *arg )
{
    err_msg( tmpl, arg );
    out_msg( opt.list ? M_FILES : M_COPIED, "        0", NULL );
    quit( EXIT_INIT );
}

void out_of_memory( void )
{
    fatal( M_NOMEM, NULL );
}

/* ^C while a question is waiting: nothing is half-done, so just go.
   Called from the INT 23h handler (DOSINT.ASM), which never returns,
   and from ask() when the ^C came in before the question did. */
void __cdecl break_exit( void )
{
    sys_break_abandon();
    in_prompt = 0;
    out_line( "" );
    quit( EXIT_BREAK );
}

/* A question and a one-key answer out of "keys", in capitals, or any key
   when "keys" is NULL.  -1 when the input runs out.  ^C ends the program
   from inside the read.  The answer is echoed as it came - "y", a CR,
   the 0 of an extended key - as MS-DOS 6.22's XCOPY echoes it.  A key
   that is no answer is echoed too, and the whole question asked again,
   when "again" is set: so 6.22 asks F/D and /P (measured 2026-12-24,
   SH61 m622X6 D8-DA, Y1-Y6, W1-W2, m622KS6; AFTER-REVIEW item 61 SD36).
   Without it the key is passed over unseen, as 6.22 passes over one at
   "Overwrite" (m622KS7).  Only the answer was echoed, in capitals, until
   then. */
int ask( const char *tmpl, const char *arg, const char *keys, int again )
{
    int key, up, pos;

    in_prompt = 1;
    out_prompt( tmpl, arg );
    for ( ;; ) {
        if ( sys_break_hit() ) {            /* a ^C already on its way */
            break_exit();
        }
        key = sys_read_key();
        if ( key < 0 ) {
            in_prompt = 0;
            out_line( "" );
            return -1;
        }
        up = ch_upper( key );
        pos = 0;
        if ( keys ) {
            while ( keys[pos] && keys[pos] != up ) {
                pos++;
            }
        }
        if ( keys == NULL || keys[pos] ) {
            in_prompt = 0;
            out_key( key );
            return up;
        }
        if ( again ) {
            out_key( key );
            out_prompt( tmpl, arg );
        }
    }
}

/* "Overwrite X (Yes/No/All)?", asked as MS-DOS 6.22's XCOPY asks it
   (measured 2026-12-24, SH61 m622TRK, m622OWKc; AFTER-REVIEW item 61
   SD42): on standard error.  A Y, N or A is shown as it was typed with
   a backspace after it, so that the next one shows in its place; any
   other key is not taken, an extended key's two bytes neither (m622F7
   XF7: F7 is passed over).  Enter ends it, and the last one shown is
   the answer; Enter before any is not taken.  Then the end of the
   line, on standard error too.  Input that runs out ends it as Enter
   would, and with nothing shown it is -1.  COPY asks the same way
   (COMMAND.COM's cp_mayover).  One key answered it, on standard
   output, until then. */
int ask_over( const char *arg )
{
    static const char back = 8;
    int key, up, answer = 0;
    char shown;

    in_prompt = 1;
    err_prompt( M_OVERWRITE, arg );
    for ( ;; ) {
        if ( sys_break_hit() ) {            /* a ^C already on its way */
            break_exit();
        }
        key = sys_read_key();
        if ( key < 0 ) {
            break;
        }
        if ( key == '\r' ) {
            if ( answer ) {
                break;
            }
            continue;
        }
        up = ch_upper( key );
        if ( up == 'Y' || up == 'N' || up == 'A' ) {
            shown = (char)key;
            err_raw( &shown, 1 );
            err_raw( &back, 1 );
            answer = up;
        }
    }
    in_prompt = 0;
    err_raw( "\r\n", 2 );
    return answer ? answer : -1;
}

/* ------------------------------------------------------------------ */
/* the command line                                                    */
/* ------------------------------------------------------------------ */

static int days_in( int month, int year )
{
    static const uint8_t days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

    if ( month == 2 && (year % 4) == 0 ) {
        return 29;                          /* 1980-2107: no century rule */
    }
    return days[month - 1];
}

/* /D:date in the country's order, any of - / . or its own separator
   between the numbers, a two-digit year in 1980-2079 */
static int parse_date( const char *text, unsigned int len, uint16_t *out )
{
    unsigned int nums[3], val;
    int digits[3], count = 0, order, month, day, year;
    char sep;
    unsigned int pos = 0;

    sys_date_format( &order, &sep );
    while ( count < 3 ) {
        val = 0;
        digits[count] = 0;
        while ( pos < len && text[pos] >= '0' && text[pos] <= '9' ) {
            if ( digits[count] == 4 ) {
                return -1;
            }
            val = val * 10 + (unsigned int)(text[pos] - '0');
            digits[count]++;
            pos++;
        }
        if ( digits[count] == 0 ) {
            return -1;
        }
        nums[count++] = val;
        if ( pos == len ) {
            break;
        }
        if ( count == 3 || (text[pos] != '-' && text[pos] != '/' && text[pos] != '.'
                            && text[pos] != sep) ) {
            return -1;
        }
        pos++;
    }
    if ( count != 3 ) {
        return -1;
    }
    if ( order == 1 ) {
        day = (int)nums[0];
        month = (int)nums[1];
        year = (int)nums[2];
    } else if ( order == 2 ) {
        year = (int)nums[0];
        month = (int)nums[1];
        day = (int)nums[2];
        digits[2] = digits[0];
    } else {
        month = (int)nums[0];
        day = (int)nums[1];
        year = (int)nums[2];
    }
    if ( digits[2] <= 2 ) {
        year += year < 80 ? 2000 : 1900;
    }
    if ( year < 1980 || year > 2107 || month < 1 || month > 12 || day < 1
         || day > days_in( month, year ) ) {
        return -1;
    }
    *out = (uint16_t)(((year - 1980) << 9) | (month << 5) | day);
    return 0;
}

static void bad_switch( const char *start, unsigned int len )
{
    char text[40];

    if ( len > sizeof( text ) - 2 ) {
        len = sizeof( text ) - 2;
    }
    text[0] = '/';
    mem_cpy( text + 1, start, len );
    text[len + 1] = 0;
    fatal( M_BADSW, text );
}

/* one switch, the text after its '/'.  From COPYCMD only /Y and /-Y
   count, and anything else there is ignored, as COPY ignores it. */
static void one_switch( const char *sw, unsigned int len, int from_env )
{
    int letter = ch_upper( sw[0] );

    if ( len == 2 && sw[0] == '-' && ch_upper( sw[1] ) == 'Y' ) {
        opt.overwrite = 0;
        return;
    }
    if ( len == 1 && letter == 'Y' ) {
        opt.overwrite = 1;
        return;
    }
    if ( from_env ) {
        return;
    }
    if ( letter == 'D' && len >= 2 && sw[1] == ':' ) {
        if ( parse_date( sw + 2, len - 2, &opt.date ) != 0 ) {
            fatal( M_BADDATE, NULL );
        }
        opt.date_mode = DATE_SINCE;
        return;
    }
    if ( len != 1 ) {
        bad_switch( sw, len );
    }
    switch ( letter ) {
    case 'A': opt.archive_only = 1;       break;
    case 'M': opt.archive_reset = 1;      break;
    case 'D': opt.date_mode = DATE_NEWER; break;
    case 'P': opt.prompt = 1;             break;
    case 'S': opt.subdirs = 1;            break;
    case 'E': opt.empty = 1;              break;
    case 'V': opt.verify = 1;             break;
    case 'W': opt.wait = 1;               break;
    case 'C': opt.cont = 1;               break;
    case 'I': opt.assume_dir = 1;         break;
    case 'Q': opt.quiet = 1;              break;
    case 'F': opt.full = 1;               break;
    case 'L': opt.list = 1;               break;
    case 'H': opt.hidden = 1;             break;
    case 'R': opt.readonly = 1;           break;
    case 'T': opt.tree = 1;               break;
    case 'U': opt.update = 1;             break;
    case 'K': opt.keep_attr = 1;          break;
    case 'N': opt.short_names = 1;        break;
    default:  bad_switch( sw, len );      break;
    }
}

static int blank( int ch )
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

/* Switches and names.  A switch runs to the next blank or '/', except
   /D:date, whose date may be written with slashes.  A name runs to the
   next blank or '/' outside quotes - no file name holds a '/' - and its
   quotes are dropped, so "C:\My Files"\*.TXT is one name. */
static void parse_line( const char *line, int from_env )
{
    const char *cur = line, *start;
    char *dst;
    unsigned int used;
    int quoted;

    for ( ;; ) {
        while ( blank( *cur ) ) {
            cur++;
        }
        if ( *cur == 0 ) {
            return;
        }
        if ( *cur == '/' ) {
            start = ++cur;
            if ( ch_upper( cur[0] ) == 'D' && cur[1] == ':' ) {
                while ( *cur && !blank( *cur ) ) {
                    cur++;
                }
            } else {
                if ( *cur == '-' ) {
                    cur++;
                }
                while ( *cur && !blank( *cur ) && *cur != '/' ) {
                    cur++;
                }
            }
            if ( cur == start ) {
                if ( !from_env ) {
                    bad_switch( start, 0 );
                }
                continue;
            }
            one_switch( start, (unsigned int)(cur - start), from_env );
            continue;
        }

        /* a name */
        quoted = 0;
        dst = nparams < 2 ? params[nparams] : NULL;
        used = 0;
        while ( *cur && (quoted || (!blank( *cur ) && *cur != '/')) ) {
            if ( *cur == '"' ) {
                quoted = !quoted;
            } else if ( dst && used < PATH_MAX - 1 ) {
                dst[used++] = *cur;
            }
            cur++;
        }
        if ( from_env ) {
            continue;
        }
        if ( dst == NULL ) {
            fatal( M_NPARMS, NULL );
        }
        dst[used] = 0;
        nparams++;
    }
}

/* /? anywhere on the line is help, whatever else is there */
static int wants_help( const char *line )
{
    for ( ; *line; line++ ) {
        if ( line[0] == '/' && line[1] == '?' ) {
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* the source and the destination                                      */
/* ------------------------------------------------------------------ */

static void check_drive( const char *path )
{
    if ( path[0] && path[1] == ':' ) {
        int drv = ch_upper( path[0] ) - 'A';
        if ( drv < 0 || drv > 25 || !sys_drive_valid( drv ) ) {
            fatal( M_BADDRIVE, NULL );
        }
    }
}

static int is_dot( const char *name )
{
    return str_icmp( name, "." ) == 0 || str_icmp( name, ".." ) == 0;
}

/* the directory part of "path" (up to its last element) into "out";
   "." when there is none, "X:." for a bare drive */
static void dir_of( const char *path, const char *last, char *out )
{
    unsigned int len = (unsigned int)(last - path);

    mem_cpy( out, path, len );
    out[len] = 0;
    if ( len == 0 ) {
        str_cpy( out, "." );
    } else if ( len == 2 && out[1] == ':' ) {
        str_catn( out, ".", PATH_MAX );
    }
}

static void full_or_fail( const char *dir, char *out )
{
    int rc = make_full( dir, out );

    if ( rc == ERR_BADDRIVE ) {
        fatal( M_BADDRIVE, NULL );
    }
    if ( rc != 0 ) {
        fatal( M_BADPATH, NULL );
    }
}

static void resolve_source( const char *arg )
{
    char dir[PATH_MAX];
    const char *last;
    uint16_t attr;
    unsigned int len;
    int isdir = 0;

    check_drive( arg );
    last = name_part( arg );
    if ( *last == 0 || is_dot( last ) ) {
        isdir = 1;
    } else if ( !has_wild( last ) ) {
        if ( sys_name_is_device( arg ) ) {
            fatal( M_FROMDEV, NULL );
        }
        if ( sys_get_attr( arg, &attr ) == 0 && (attr & ATTR_DIR) ) {
            isdir = 1;
        }
    }

    if ( isdir ) {
        str_cpy( dir, *arg ? arg : "." );
        str_cpy( job.src_disp, arg );
        len = str_len( job.src_disp );
        if ( len && job.src_disp[len - 1] != '\\' && job.src_disp[len - 1] != ':' ) {
            str_catn( job.src_disp, "\\", PATH_MAX );
        }
        str_cpy( job.pattern, "*.*" );
    } else {
        str_cpy( job.pattern, last );
        len = (unsigned int)(last - arg);
        mem_cpy( job.src_disp, arg, len );
        job.src_disp[len] = 0;
        dir_of( arg, last, dir );
    }
    full_or_fail( dir, job.src_full );
    if ( str_len( job.src_full ) > 3
         && (sys_get_attr( job.src_full, &attr ) != 0 || !(attr & ATTR_DIR)) ) {
        fatal( M_BADPATH, NULL );
    }
    end_slash( job.src_full );
    multi = isdir || has_wild( job.pattern ) || opt.subdirs;
}

static void resolve_dest( const char *arg )
{
    char dir[PATH_MAX];
    const char *last;
    uint16_t attr;
    int isdir, key;

    job.tmpl[0] = 0;
    if ( arg == NULL || *arg == 0 ) {
        full_or_fail( ".", job.dst_full );
        end_slash( job.dst_full );
        return;
    }
    check_drive( arg );
    last = name_part( arg );
    if ( *last == 0 || is_dot( last ) ) {
        isdir = 1;
    } else if ( sys_get_attr( arg, &attr ) == 0 ) {
        isdir = (attr & ATTR_DIR) != 0;
        if ( !isdir && sys_name_is_device( arg ) ) {
            fatal( M_TODEV, NULL );
        }
    } else if ( has_wild( last ) ) {
        isdir = 0;
    } else if ( sys_name_is_device( arg ) ) {
        fatal( M_TODEV, NULL );
    } else if ( opt.assume_dir && multi ) {
        isdir = 1;
    } else {
        key = ask( M_FILEDIR, short_form( last ), "FD", 1 );
        if ( key < 0 ) {
            quit( EXIT_INIT );
        }
        isdir = key == 'D';
    }

    if ( isdir ) {
        full_or_fail( arg, job.dst_full );
    } else {
        dir_of( arg, last, dir );
        full_or_fail( dir, job.dst_full );
        str_cpy( job.tmpl, last );
    }
    end_slash( job.dst_full );
}

/* ------------------------------------------------------------------ */

void xcopy_main( void )
{
    const char *env;
    int code;

    heap_setup( 32u * 1024u, 64u );         /* the heap grows 32K at a time */
    sys_init();
    sys_break_install();
    if ( wants_help( sys_cmdline() ) ) {
        out_text( M_HELP );
        quit( EXIT_OK );
    }
    /* "Overwrite" is not asked from a batch file or a /C command,
       unless COPYCMD or the line says /-Y, as MS-DOS 6.22's XCOPY has
       it (measured 2026-12-24, SH61 m622OW1 XB0-XC4, m622OWKc
       XK0-XKB0; AFTER-REVIEW item 61 SQ26).  It was asked everywhere
       until then. */
    opt.overwrite = sys_in_batch();
    env = sys_getenv( "COPYCMD" );
    if ( env ) {
        parse_line( env, 1 );
    }
    parse_line( sys_cmdline(), 0 );
    if ( nparams == 0 ) {
        fatal( M_NPARMS, NULL );
    }
    if ( opt.empty || opt.tree ) {
        opt.subdirs = 1;
    }

    resolve_source( params[0] );
    resolve_dest( nparams > 1 ? params[1] : NULL );

    if ( opt.subdirs
         && str_nicmp( job.dst_full, job.src_full, str_len( job.src_full ) ) == 0 ) {
        fatal( M_CYCLIC, NULL );
    }
    job.same_dir = str_icmp( job.dst_full, job.src_full ) == 0;

    /* the key after the /W line, echoed on it (m622KS6 K1-K4, m622X6
       W1-W2) */
    if ( opt.wait && ask( M_PRESSKEY, NULL, NULL, 0 ) < 0 ) {
        quit( EXIT_INIT );
    }
    if ( opt.verify ) {
        old_verify = sys_get_verify();
        sys_set_verify( 1 );
    }
    code = copy_run();
    quit( code );
}
