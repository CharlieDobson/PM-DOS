/*
 * COPY.C - the walk through the source tree, and the copying.
 *
 * ONE DIRECTORY AT A TIME, READ WHOLE BEFORE ANYTHING IS DONE WITH IT.
 * Each directory's matching files are listed into memory and the search
 * closed before the first one is copied, and its subdirectories likewise
 * before the first one is entered.  Two reasons.  A search left open
 * while files are created can meet its own copies - "XCOPY * *.BAK" in
 * one directory would copy the copies - and a search held open at every
 * level of a deep tree would run out of the kernel's find handles
 * (thirty-two) long before the tree ran out of levels.
 *
 * Files are listed before subdirectories and a directory's files are
 * copied before its subdirectories are entered, in directory order,
 * which is the order DOS's XCOPY shows them in.
 *
 * A DESTINATION DIRECTORY IS MADE WHEN SOMETHING NEEDS IT: when the
 * first file is copied into it, or - with /E - when the walk reaches
 * it, empty or not.  So /S without /E leaves no empty directories
 * behind, including the top one when nothing at all matched.
 */
#include "xcopy.h"

/* a listed directory entry: this header, then the name and the 8.3 name */
typedef struct {
    uint32_t size;
    uint16_t time, date;
    uint8_t  attr;
    uint8_t  namelen;           /* strlen( name ), at most 255 */
} ENTRY;

typedef struct {
    uint8_t     *buf;
    unsigned int used, cap;
} ELIST;

#define COPYBUF_MAX (64u * 1024u)

static char         src_rel[PATH_MAX];  /* below the source dir, '\'-ended */
static char         dst_rel[PATH_MAX];  /* the same below the destination */
static char         made[PATH_MAX];     /* the last directory known to exist */
static uint8_t     *copybuf;
static unsigned int copylen;
static unsigned int copied;             /* files copied, or listed with /L */
static unsigned int matched;            /* files the pattern found at all */
static int          too_long;           /* a path would not fit */
static int          unlisted;           /* a source directory not read to the end */
static int          errors;
static int          error_exit;
static int          overwrite_all;
static int          broken;             /* ^C */
static int          reading_said;       /* "Reading source file(s)..." */

/* ------------------------------------------------------------------ */
/* the lists                                                           */
/* ------------------------------------------------------------------ */

/* 0, or ERR_NOMEM when the list cannot grow: what is listed stays */
static int list_add( ELIST *list, const FINDREC *rec )
{
    unsigned int nlen = str_len( rec->name ), alen = str_len( rec->alias );
    unsigned int need = sizeof( ENTRY ) + nlen + 1 + alen + 1;
    unsigned int cap;
    ENTRY *ent;
    uint8_t *grown;

    if ( nlen > 255 ) {
        too_long = 1;
        return 0;
    }
    need = (need + 3) & ~3u;
    if ( list->used + need > list->cap ) {
        cap = list->cap ? list->cap * 2 : 2048;
        while ( list->used + need > cap ) {
            cap *= 2;
        }
        grown = (uint8_t *)try_alloc( cap );
        if ( grown == NULL ) {
            return ERR_NOMEM;
        }
        if ( list->used ) {
            mem_cpy( grown, list->buf, list->used );
        }
        xfree( list->buf );
        list->buf = grown;
        list->cap = cap;
    }
    ent = (ENTRY *)(list->buf + list->used);
    ent->size = rec->size;
    ent->time = rec->time;
    ent->date = rec->date;
    ent->attr = rec->attr;
    ent->namelen = (uint8_t)nlen;
    mem_cpy( ent + 1, rec->name, nlen + 1 );
    mem_cpy( (uint8_t *)(ent + 1) + nlen + 1, rec->alias, alen + 1 );
    list->used += need;
    return 0;
}

static ENTRY *list_next( ELIST *list, unsigned int *pos )
{
    ENTRY *ent;
    unsigned int nlen, alen;

    if ( *pos >= list->used ) {
        return NULL;
    }
    ent = (ENTRY *)(list->buf + *pos);
    nlen = ent->namelen;
    alen = str_len( (char *)(ent + 1) + nlen + 1 );
    *pos += (sizeof( ENTRY ) + nlen + 1 + alen + 1 + 3) & ~3u;
    return ent;
}

static const char *ent_name( const ENTRY *ent )
{
    return (const char *)(ent + 1);
}

static const char *ent_alias( const ENTRY *ent )
{
    return (const char *)(ent + 1) + ent->namelen + 1;
}

/* a search's answer that only says there is nothing more: 0; anything
   else is a directory that could not be read */
static int search_end( int rc )
{
    return rc == ERR_NOFILE || rc == ERR_NOMORE ? 0 : rc;
}

/* every entry of "dir" matching "pattern": files, or directories.  0,
   none included; or the error that stopped the search - ERR_NOMEM when
   the list would not fit in memory - with what was found before it on
   the list */
static int list_dir( const char *dir, const char *pattern, int dirs, ELIST *list )
{
    char spec[PATH_MAX];
    FINDREC rec;
    uint32_t handle;
    uint16_t attrs;
    int rc;

    if ( !str_cpyn( spec, dir, sizeof( spec ) ) || !str_catn( spec, pattern, sizeof( spec ) ) ) {
        too_long = 1;
        return 0;
    }
    attrs = ATTR_READONLY | ATTR_HIDDEN | ATTR_SYSTEM | ATTR_ARCHIVE;
    if ( dirs ) {
        attrs |= ATTR_DIR | (ATTR_DIR << 8);    /* allowed, and required */
    }
    rc = sys_find_first( spec, attrs, &rec, &handle );
    if ( rc != 0 ) {
        return search_end( rc );
    }
    do {
        if ( dirs ) {
            if ( !(rec.attr & ATTR_DIR) || str_icmp( rec.name, "." ) == 0
                 || str_icmp( rec.name, ".." ) == 0 ) {
                continue;
            }
        } else if ( rec.attr & (ATTR_DIR | ATTR_VOLUME) ) {
            continue;
        }
        rc = list_add( list, &rec );
        if ( rc != 0 ) {
            break;
        }
    } while ( (rc = sys_find_next( handle, &rec )) == 0 );
    sys_find_close( handle );
    return search_end( rc );
}

/* ------------------------------------------------------------------ */
/* errors                                                              */
/* ------------------------------------------------------------------ */

/* say why, count it, and stop unless /C.  The errorlevel is the first
   error's, except that a full disk's (4) stands over any other. */
static int report_error( const char *why, int level )
{
    err_msg( why, NULL );                   /* "Access denied", m622KS7 */
    errors++;
    if ( level == EXIT_INIT || error_exit == 0 ) {
        error_exit = level;
    }
    return opt.cont ? 0 : -1;
}

/* a DOS error code, said as text */
static int code_error( int code )
{
    return report_error( msg_error( code ), code == ERR_DISKFULL ? EXIT_INIT : EXIT_WRITE );
}

/* one file went wrong */
static int file_error( int code, const char *src, const char *dst )
{
    if ( opt.quiet ) {
        out_msg( M_COPYERR, src, dst );
    }
    return code_error( code );
}

/* A source directory could not be read to the end: its name, which no
   line has shown yet, and why.  ERR_NOMEM is a directory too large, with
   an errorlevel of its own: XCOPY's list of it would not fit in memory,
   or - on a share - the redirector's would not (SMBFS lists a directory
   whole at the find-first and answers 8 when its matches pass 65,535 or
   its memory).  A local find never fails for a directory's size: the
   kernel walks the entries one by one.  The rest keep their own text and
   errorlevel 5 - "Too many open files" is the kernel's 32 searches in
   use, the others a disk's or a network's errors. */
static int dir_error( int code, const char *dir )
{
    out_line( dir );
    unlisted = 1;
    if ( code == ERR_NOMEM ) {
        return report_error( M_DIRBIG, EXIT_DIRBIG );
    }
    return code_error( code );
}

static int check_break( void )
{
    if ( sys_break_hit() ) {
        broken = 1;
    }
    return broken;
}

/* ------------------------------------------------------------------ */
/* the destination tree                                                */
/* ------------------------------------------------------------------ */

/* job.dst_full + dst_rel exists, making whatever of it does not */
static int ensure_dir( void )
{
    char path[PATH_MAX];
    uint16_t attr;
    unsigned int len, pos;
    int rc;

    if ( !str_cpyn( path, job.dst_full, sizeof( path ) )
         || !str_catn( path, dst_rel, sizeof( path ) ) ) {
        too_long = 1;
        return -1;
    }
    if ( str_icmp( path, made ) == 0 || opt.list ) {
        return 0;
    }
    len = str_len( path );
    for ( pos = 3; pos < len; pos++ ) {         /* past "X:\" */
        if ( path[pos] != '\\' ) {
            continue;
        }
        path[pos] = 0;
        rc = sys_get_attr( path, &attr );
        if ( rc == 0 && !(attr & ATTR_DIR) ) {
            rc = ERR_ACCESS;                    /* a file of that name */
        } else if ( rc != 0 ) {
            rc = sys_mkdir( path );
        }
        if ( rc != 0 ) {
            err_msg( M_MKDIR, path );
            errors++;
            error_exit = error_exit ? error_exit : EXIT_WRITE;
            path[pos] = '\\';
            return opt.cont ? 1 : -1;
        }
        path[pos] = '\\';
    }
    str_cpy( made, path );
    return 0;
}

/* ------------------------------------------------------------------ */
/* one file                                                            */
/* ------------------------------------------------------------------ */

/* the bytes, the time and the attributes.  0, or a DOS error code.  The
   close of the copy counts: it is where the last data and the
   directory entry are written. */
static int copy_data( const char *src, const char *dst, const ENTRY *ent )
{
    uint32_t in, out, total;
    unsigned int got, put;
    uint16_t attr;
    int rc, closed;

    rc = sys_open_read( src, &in );
    if ( rc != 0 ) {
        return rc;
    }
    rc = sys_create( dst, &out );
    if ( rc != 0 ) {
        sys_close( in );
        return rc;
    }
    /* A read shorter than the buffer has met the end of the file; when
       the size the directory gave has been read as well, no last read is
       made only to have 0 back.  A file listed as empty is still read
       once, and a file that has grown since it was listed is read to its
       new end: data written after the listing is not left out. */
    got = copylen;
    for ( total = 0; got == copylen || total < ent->size; total += got ) {
        if ( check_break() ) {
            rc = -1;
            break;
        }
        rc = sys_read( in, copybuf, copylen, &got );
        if ( rc != 0 || got == 0 ) {
            break;
        }
        rc = sys_write( out, copybuf, got, &put );
        if ( rc != 0 ) {
            break;
        }
    }
    if ( rc == 0 ) {
        rc = sys_set_ftime( out, ent->time, ent->date );
    }
    closed = sys_close( out );
    if ( rc == 0 ) {
        rc = closed;
    }
    sys_close( in );
    if ( rc != 0 ) {
        sys_delete_nokeep( dst );               /* never leave half a file */
        return rc;
    }
    if ( opt.keep_attr ) {
        attr = ent->attr & (ATTR_READONLY | ATTR_HIDDEN | ATTR_SYSTEM | ATTR_ARCHIVE);
    } else {
        attr = (ent->attr & (ATTR_HIDDEN | ATTR_SYSTEM)) | ATTR_ARCHIVE;
    }
    sys_set_attr( dst, attr );
    if ( opt.archive_reset ) {
        sys_set_attr( src, ent->attr & (ATTR_READONLY | ATTR_HIDDEN | ATTR_SYSTEM) );
    }
    return 0;
}

/* what is at "path" already: 0 and its entry, or not there */
static int probe( const char *path, FINDREC *rec )
{
    uint32_t handle;

    if ( has_wild( path ) ) {
        return -1;
    }
    if ( sys_find_first( path, ATTR_READONLY | ATTR_HIDDEN | ATTR_SYSTEM | ATTR_ARCHIVE
                         | ATTR_DIR, rec, &handle ) != 0 ) {
        return -1;
    }
    sys_find_close( handle );
    return 0;
}

static int newer( const ENTRY *ent, const FINDREC *there )
{
    if ( ent->date != there->date ) {
        return ent->date > there->date;
    }
    return ent->time > there->time;
}

/* "Reading source file(s)..." on standard output above the first name,
   once a file is about to be copied, as MS-DOS 6.22's XCOPY writes it:
   after the F/D answer and the /W key, never with /P, and not when
   nothing is copied (measured 2026-12-24, SH61 m622X5, m622L6, m622KS5;
   AFTER-REVIEW item 61 SD19) - or above "File cannot be copied onto
   itself" (m622X6 E8; SD36).  6.22 says it again each time its memory
   is full; this copies file by file and says it once.  /L and /Q copy
   nothing or show nothing, and say nothing either. */
static void say_reading( void )
{
    if ( !reading_said && !opt.prompt && !opt.list && !opt.quiet ) {
        out_line( M_READING );
        reading_said = 1;
    }
}

/* -1 stops the whole copy, 0 goes on */
static int do_file( const ENTRY *ent )
{
    char src[PATH_MAX], disp[PATH_MAX], dst[PATH_MAX], name[PATH_MAX];
    FINDREC there;
    int exists, rc, key, asked = 0;

    if ( (ent->attr & (ATTR_HIDDEN | ATTR_SYSTEM)) && !opt.hidden ) {
        return 0;
    }
    matched++;
    if ( (opt.archive_only || opt.archive_reset) && !(ent->attr & ATTR_ARCHIVE) ) {
        return 0;
    }
    if ( opt.date_mode == DATE_SINCE && ent->date < opt.date ) {
        return 0;
    }

    /* the names: where it is, how it is shown, where it goes */
    if ( job.tmpl[0] ) {
        map_name( opt.short_names ? ent_alias( ent ) : ent_name( ent ), job.tmpl, name );
    } else {
        str_cpy( name, opt.short_names ? ent_alias( ent ) : ent_name( ent ) );
    }
    if ( !str_cpyn( src, job.src_full, PATH_MAX ) || !str_catn( src, src_rel, PATH_MAX )
         || !str_catn( src, ent_name( ent ), PATH_MAX )
         || !str_cpyn( disp, job.src_disp, PATH_MAX ) || !str_catn( disp, src_rel, PATH_MAX )
         || !str_catn( disp, ent_name( ent ), PATH_MAX )
         || !str_cpyn( dst, job.dst_full, PATH_MAX ) || !str_catn( dst, dst_rel, PATH_MAX )
         || !str_catn( dst, name, PATH_MAX ) ) {
        too_long = 1;
        return 0;
    }

    /* /T makes only the directory: what is there already matters only
       to /U and /D */
    if ( opt.tree && !opt.update && opt.date_mode != DATE_NEWER ) {
        return ensure_dir() < 0 ? -1 : 0;
    }
    exists = probe( dst, &there ) == 0;
    if ( opt.update && !exists ) {
        return 0;
    }
    if ( opt.date_mode == DATE_NEWER && exists && !newer( ent, &there ) ) {
        return 0;
    }
    if ( opt.tree ) {
        return ensure_dir() < 0 ? -1 : 0;       /* the directory, not the file */
    }

    if ( job.same_dir && src_rel[0] == 0 && (str_icmp( name, ent_name( ent ) ) == 0
                                             || str_icmp( name, ent_alias( ent ) ) == 0) ) {
        say_reading();
        err_msg( M_SELF, NULL );
        errors++;
        error_exit = EXIT_INIT;
        return opt.cont ? 0 : -1;
    }

    if ( opt.prompt ) {
        key = ask( M_YESNO, disp, "YN", 1 );
        if ( key < 0 || broken ) {
            return -1;
        }
        if ( key == 'N' ) {
            return 0;
        }
    }
    if ( exists && !opt.list ) {
        if ( there.attr & ATTR_DIR ) {
            if ( !opt.quiet ) {
                out_line( disp );
            }
            return file_error( ERR_ACCESS, disp, dst );
        }
        /* "Reading source file(s)..." comes before the question, and
           the name is not shown after one, as MS-DOS 6.22's XCOPY asks
           (measured 2026-12-24, SH61 m622TRK, m622OW1, m622OWKc;
           AFTER-REVIEW item 61 SD42).  The question came first, and the
           name after a Y, until then. */
        if ( !opt.overwrite && !overwrite_all ) {
            say_reading();
            key = ask_over( dst );
            if ( key < 0 || broken ) {
                return -1;
            }
            if ( key == 'N' ) {
                return 0;
            }
            if ( key == 'A' ) {
                overwrite_all = 1;
            }
            asked = 1;
        }
    }

    say_reading();
    if ( opt.full ) {
        out_msg( M_ARROW, src, dst );
    } else if ( !opt.quiet && !asked ) {
        out_line( disp );
    }
    if ( opt.list ) {
        copied++;
        return 0;
    }

    rc = ensure_dir();
    if ( rc != 0 ) {
        return rc < 0 ? -1 : 0;
    }
    if ( exists && (there.attr & (ATTR_READONLY | ATTR_HIDDEN | ATTR_SYSTEM)) ) {
        if ( (there.attr & ATTR_READONLY) && !opt.readonly ) {
            return file_error( ERR_ACCESS, disp, dst );
        }
        sys_set_attr( dst, there.attr & ATTR_ARCHIVE );
    }
    rc = copy_data( src, dst, ent );
    if ( broken ) {
        return -1;
    }
    if ( rc != 0 ) {
        return file_error( rc, disp, dst );
    }
    copied++;
    return 0;
}

/* ------------------------------------------------------------------ */
/* the walk                                                            */
/* ------------------------------------------------------------------ */

static int walk( void )
{
    char dir[PATH_MAX];
    ELIST files, subs;
    ENTRY *ent;
    unsigned int pos, slen, dlen;
    int rc = 0;

    mem_set( &files, 0, sizeof( files ) );
    mem_set( &subs, 0, sizeof( subs ) );
    if ( !str_cpyn( dir, job.src_full, sizeof( dir ) ) || !str_catn( dir, src_rel, sizeof( dir ) ) ) {
        too_long = 1;
        return 0;
    }

    if ( opt.empty ) {                          /* /E: every level, empty or not */
        if ( ensure_dir() < 0 ) {
            return -1;
        }
    }

    /* A directory that could not be read to the end is an error like a
       file that could not be copied; with /C what was listed is copied. */
    rc = list_dir( dir, job.pattern, 0, &files );
    if ( rc != 0 ) {
        rc = dir_error( rc, dir );
    }
    for ( pos = 0; rc == 0 && (ent = list_next( &files, &pos )) != NULL; ) {
        if ( check_break() ) {
            rc = -1;
            break;
        }
        rc = do_file( ent );
    }
    xfree( files.buf );

    if ( rc == 0 && opt.subdirs ) {
        rc = list_dir( dir, "*.*", 1, &subs );
        if ( rc != 0 ) {
            rc = dir_error( rc, dir );
        }
        slen = str_len( src_rel );
        dlen = str_len( dst_rel );
        for ( pos = 0; rc == 0 && (ent = list_next( &subs, &pos )) != NULL; ) {
            if ( check_break() ) {
                rc = -1;
                break;
            }
            if ( (ent->attr & (ATTR_HIDDEN | ATTR_SYSTEM)) && !opt.hidden ) {
                continue;
            }
            if ( !str_catn( src_rel, ent_name( ent ), PATH_MAX - 1 )
                 || !str_catn( src_rel, "\\", PATH_MAX - 1 )
                 || !str_catn( dst_rel, opt.short_names ? ent_alias( ent ) : ent_name( ent ),
                               PATH_MAX - 1 )
                 || !str_catn( dst_rel, "\\", PATH_MAX - 1 ) ) {
                too_long = 1;
            } else {
                rc = walk();
            }
            src_rel[slen] = 0;
            dst_rel[dlen] = 0;
        }
        xfree( subs.buf );
    }
    return rc;
}

int copy_run( void )
{
    char count[16];

    copylen = COPYBUF_MAX;
    while ( (copybuf = (uint8_t *)try_alloc( copylen )) == NULL ) {
        copylen /= 2;
        if ( copylen < 512 ) {
            out_of_memory();
        }
    }
    src_rel[0] = 0;
    dst_rel[0] = 0;
    made[0] = 0;

    walk();

    if ( broken ) {
        return EXIT_BREAK;
    }
    /* nothing matched - unless what was not listed might have */
    if ( matched == 0 && !opt.tree && !unlisted ) {
        out_msg( M_NOTFOUND, short_form( job.pattern ), NULL );
    }
    if ( too_long ) {
        out_line( M_LONGWARN );
    }
    fmt_dec( copied, 9, count );
    out_msg( opt.list ? M_FILES : M_COPIED, count, NULL );
    if ( error_exit ) {
        return error_exit;
    }
    if ( opt.tree ) {
        return EXIT_OK;
    }
    return copied ? EXIT_OK : EXIT_NONE;
}
