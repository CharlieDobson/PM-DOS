/*
 * CACHE.C - the disk cache (CACHE.H).
 *
 * THE LIST is in memory while Cerulean runs and in INDEX.TMP between
 * runs: a line for each thing known about an entry, a line with a dot
 * after each entry.  It is written when Cerulean ends and after every
 * few files stored; a crash loses at most those few, and what a crash
 * leaves in the folder without a line in the list is removed at the
 * next start.
 */
#include "cache.h"
#include "sys.h"
#include "fileput.h"

#define ENTRY_MOST      0x800000UL      /* a file bigger than this is not kept */
#define FILE_LAST       0xFFFFFFFUL     /* the last number a file's name can say: seven digits */
#define WRITE_EVERY     12              /* stores between writings of the list */

static char     dir[PATH_LEN];
static int      dir_ok;
static CENTRY  *entries;
static uint32_t next_file = 1, use_count = 1;
static uint32_t held_bytes, limit_bytes = 20UL * 1024 * 1024;
static int      unsaved;

/* ------------------------------------------------------------------ */
/* times                                                               */
/* ------------------------------------------------------------------ */

/* days from 1970-01-01 to a date */
static int32_t days_to( int year, int month, int day )
{
    static const uint16_t before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int32_t years = year - 1970, days;

    if ( month < 1 || month > 12 ) month = 1;
    days = years * 365 + ( year - 1969 ) / 4 - ( year - 1901 ) / 100 + ( year - 1601 ) / 400;
    days += before[month - 1] + day - 1;
    if ( month > 2 && ( year % 4 == 0 && ( year % 100 != 0 || year % 400 == 0 ) ) ) days++;
    return days;
}

static uint32_t stamp_of( int year, int month, int day, int hour, int minute, int second )
{
    if ( year < 1970 ) return 1;        /* before the count begins: as early as can be said */
    if ( year > 2100 ) year = 2100;
    return (uint32_t)days_to( year, month, day ) * 86400UL + (uint32_t)hour * 3600UL + (uint32_t)minute * 60UL +
           (uint32_t)second;
}

uint32_t stamp_now( void )
{
    DATETIME now;

    sys_now( &now );
    return stamp_of( now.year, now.month, now.day, now.hour, now.minute, now.second );
}

uint32_t stamp_parse( const char *text )
{
    static const char months[] = "janfebmaraprmayjunjulaugsepoctnovdec";
    int year = -1, month = 0, day = 0, hour = 0, minute = 0, second = 0, have_time = 0;

    while ( *text ) {
        if ( IS_ALPHA( *text ) ) {
            const char *word = text;
            int         i;

            while ( IS_ALPHA( *text ) ) text++;
            if ( text - word >= 3 && month == 0 ) {
                for ( i = 0; i < 12; i++ ) {
                    if ( str_nicmp( word, months + i * 3, 3 ) == 0 ) month = i + 1;
                }
            }
        } else if ( IS_DIGIT( *text ) ) {
            unsigned int value = 0, digits = 0;

            while ( IS_DIGIT( *text ) ) {
                if ( value < 100000 ) value = value * 10 + (unsigned int)( *text - '0' );
                digits++;
                text++;
            }
            if ( *text == ':' && !have_time ) {
                /* hours:minutes:seconds */
                unsigned int parts[3], count = 1;

                parts[0] = value;
                parts[1] = parts[2] = 0;
                while ( *text == ':' && count < 3 ) {
                    text++;
                    value = 0;
                    while ( IS_DIGIT( *text ) ) {
                        if ( value < 100 ) value = value * 10 + (unsigned int)( *text - '0' );
                        text++;
                    }
                    parts[count++] = value;
                }
                hour = (int)MIN( parts[0], 23 );
                minute = (int)MIN( parts[1], 59 );
                second = (int)MIN( parts[2], 59 );
                have_time = 1;
            } else if ( digits >= 4 ) {
                year = (int)value;
            } else if ( day == 0 && value >= 1 && value <= 31 ) {
                day = (int)value;
            } else if ( year < 0 ) {
                year = (int)( value < 70 ? 2000 + value : 1900 + value );       /* two digits */
            }
        } else {
            text++;
        }
    }
    if ( year < 0 || month == 0 || day == 0 ) return 0;
    return stamp_of( year, month, day, hour, minute, second );
}

/* ------------------------------------------------------------------ */
/* the folder and the files                                            */
/* ------------------------------------------------------------------ */
const char *cache_dir( void )
{
    return dir_ok ? dir : NULL;
}

static int file_name( uint32_t number, char *path )
{
    return sfmt( path, PATH_LEN, "%s\\C%07X.TMP", dir, (unsigned int)( number & 0xFFFFFFFUL ) ) > 0;
}

/* a folder that can be written to: made if need be, and tried */
static int dir_try( const char *parent )
{
    char     probe[PATH_LEN];
    uint32_t handle;
    unsigned int len = str_len( parent );

    if ( len == 0 || len + 24 > PATH_LEN ) return 0;
    str_cpy( dir, parent );
    if ( dir[len - 1] != '\\' && dir[len - 1] != '/' && dir[len - 1] != ':' ) dir[len++] = '\\';
    str_cpy( dir + len, "NETCACHE" );
    sys_mkdir( dir );                   /* it may be there already */
    sfmt( probe, sizeof( probe ), "%s\\PROBE.TMP", dir );
    if ( sys_create( probe, &handle ) != 0 ) return 0;
    sys_close( handle );
    sys_delete_nokeep( probe );
    return 1;
}

static void entry_free( CENTRY *entry )
{
    xfree( entry->url );
    xfree( entry->etag );
    xfree( entry->modified );
    xfree( entry );
}

static void unlink_entry( CENTRY *entry )
{
    CENTRY **link;

    for ( link = &entries; *link; link = &( *link )->next ) {
        if ( *link == entry ) {
            *link = entry->next;
            break;
        }
    }
    held_bytes -= MIN( held_bytes, entry->size );
}

void cache_drop( CENTRY *entry )
{
    char path[PATH_LEN];

    if ( entry == NULL ) return;
    if ( dir_ok && file_name( entry->file, path ) ) sys_delete_nokeep( path );
    unlink_entry( entry );
    entry_free( entry );
    unsaved++;
}

CENTRY *cache_find( const char *url )
{
    uint32_t hash = hash_bytes( url, str_len( url ) );
    CENTRY  *entry;

    for ( entry = entries; entry; entry = entry->next ) {
        if ( entry->hash == hash && str_cmp( entry->url, url ) == 0 ) return entry;
    }
    return NULL;
}

uint8_t *cache_read( CENTRY *entry, unsigned int *len )
{
    char         path[PATH_LEN];
    uint32_t     handle, size = 0;
    unsigned int done = 0;
    uint8_t     *data;

    *len = 0;
    if ( !dir_ok || !file_name( entry->file, path ) || sys_open_read( path, &handle ) != 0 ) {
        cache_drop( entry );
        return NULL;
    }
    /* the file must be the one that was stored: its size is known */
    if ( sys_file_size( handle, &size ) != 0 || size != entry->size ) {
        sys_close( handle );
        cache_drop( entry );
        return NULL;
    }
    data = (uint8_t *)try_alloc( size + 1 );
    if ( data == NULL ) {
        sys_close( handle );
        return NULL;                    /* no memory: the entry is still good */
    }
    if ( sys_read( handle, data, size, &done ) != 0 || done != size ) {
        sys_close( handle );
        xfree( data );
        cache_drop( entry );
        return NULL;
    }
    sys_close( handle );
    data[size] = 0;
    *len = size;
    entry->used = use_count++;
    return data;
}

/* ------------------------------------------------------------------ */
/* the list on the disk                                                */
/* ------------------------------------------------------------------ */
static void put_line( BUF *out, int kind, const char *text )
{
    if ( text == NULL || text[0] == 0 ) return;
    buf_putc( out, kind );
    buf_putc( out, ' ' );
    buf_puts( out, text );
    buf_putc( out, '\n' );
}

static void index_write( void )
{
    BUF          out;
    CENTRY      *entry;
    char         path[PATH_LEN], line[96];

    if ( !dir_ok ) return;
    buf_init( &out );
    buf_puts( &out, "CERULEAN CACHE 1\n" );
    for ( entry = entries; entry; entry = entry->next ) {
        put_line( &out, 'U', entry->url );
        sfmt( line, sizeof( line ), "%x %u %u %u %u", (unsigned int)entry->file, (unsigned int)entry->size,
              (unsigned int)entry->stored, (unsigned int)entry->fresh_until, (unsigned int)entry->used );
        put_line( &out, 'F', line );
        put_line( &out, 'M', entry->mime );
        put_line( &out, 'C', entry->charset );
        put_line( &out, 'E', entry->etag );
        put_line( &out, 'L', entry->modified );
        buf_puts( &out, ".\n" );
    }
    sfmt( path, sizeof( path ), "%s\\INDEX.TMP", dir );
    if ( !out.failed ) file_replace( path, out.data, out.len );
    buf_free( &out );
    unsaved = 0;
}

/* a number off the front of *text, in decimal or hexadecimal */
static uint32_t take_number( const char **text, int hex )
{
    uint32_t value = 0;

    while ( **text == ' ' ) ( *text )++;
    for ( ;; ( *text )++ ) {
        int digit = hex ? hex_val( **text ) : ( IS_DIGIT( **text ) ? **text - '0' : -1 );

        if ( digit < 0 ) break;
        value = value * ( hex ? 16 : 10 ) + (uint32_t)digit;
    }
    return value;
}

/* An entry of the list as read: is it one this program could have
   written?  A size or a file number that is not would throw out the
   count of bytes held, or name a file twice. */
static int index_sane( const CENTRY *entry )
{
    const CENTRY *other;

    if ( entry->file == 0 || entry->file > FILE_LAST || entry->size == 0 || entry->size > ENTRY_MOST ) return 0;
    for ( other = entries; other; other = other->next ) {
        if ( other->file == entry->file ) return 0;
    }
    return 1;
}

static void index_read( void )
{
    char         path[PATH_LEN];
    uint32_t     handle, size = 0;
    unsigned int done = 0, pos;
    char        *text;
    CENTRY      *entry = NULL;

    sfmt( path, sizeof( path ), "%s\\INDEX.TMP", dir );
    if ( sys_open_read( path, &handle ) != 0 ) return;
    if ( sys_file_size( handle, &size ) != 0 || size > 0x400000UL || ( text = (char *)try_alloc( size + 1 ) ) == NULL ) {
        sys_close( handle );
        return;
    }
    if ( sys_read( handle, text, size, &done ) != 0 ) done = 0;
    sys_close( handle );
    text[done] = 0;
    if ( done < 17 || mem_cmp( text, "CERULEAN CACHE 1\n", 17 ) != 0 ) {
        xfree( text );
        return;
    }
    for ( pos = 17; pos < done; ) {
        char        *line = text + pos, *end = line;
        const char  *value;
        unsigned int len;

        while ( *end && *end != '\n' ) end++;
        pos = (unsigned int)( end - text ) + 1;         /* past the line's end, whatever ended it */
        *end = 0;
        len = (unsigned int)( end - line );
        if ( len > 0 && line[len - 1] == '\r' ) line[--len] = 0;
        if ( len == 1 && line[0] == '.' ) {
            /* the entry is complete: it counts when it has an address
               and a file */
            if ( entry && entry->url && index_sane( entry ) ) {
                entry->hash = hash_bytes( entry->url, str_len( entry->url ) );
                entry->next = entries;
                entries = entry;
                held_bytes += entry->size;
                if ( entry->file >= next_file ) next_file = entry->file + 1;
                if ( entry->used >= use_count ) use_count = entry->used + 1;
            } else if ( entry ) {
                entry_free( entry );
            }
            entry = NULL;
            continue;
        }
        if ( len < 3 || line[1] != ' ' ) continue;
        if ( entry == NULL ) {
            entry = (CENTRY *)try_alloc( sizeof( *entry ) );
            if ( entry == NULL ) break;
            mem_set( entry, 0, sizeof( *entry ) );
        }
        value = line + 2;
        switch ( line[0] ) {
        case 'U':
            if ( entry->url == NULL ) entry->url = try_dup( value );
            break;
        case 'F':
            entry->file = take_number( &value, 1 );
            entry->size = take_number( &value, 0 );
            entry->stored = take_number( &value, 0 );
            entry->fresh_until = take_number( &value, 0 );
            entry->used = take_number( &value, 0 );
            break;
        case 'M':
            str_cpyn( entry->mime, value, sizeof( entry->mime ) );
            break;
        case 'C':
            str_cpyn( entry->charset, value, sizeof( entry->charset ) );
            break;
        case 'E':
            if ( entry->etag == NULL ) entry->etag = try_dup( value );
            break;
        case 'L':
            if ( entry->modified == NULL ) entry->modified = try_dup( value );
            break;
        default:
            break;
        }
    }
    if ( entry ) entry_free( entry );
    xfree( text );
}

/* the files in the folder that the list does not know: removed */
static void sweep( void )
{
    char     pattern[PATH_LEN], path[PATH_LEN];
    FINDREC  found;
    uint32_t handle;
    CENTRY  *entry;

    sfmt( pattern, sizeof( pattern ), "%s\\C???????.TMP", dir );
    if ( sys_find_first( pattern, 0x27, &found, &handle ) != 0 ) return;
    do {
        const char *digits = found.name + 1;
        uint32_t    number = take_number( &digits, 1 );

        for ( entry = entries; entry && entry->file != number; entry = entry->next ) {
        }
        if ( entry == NULL && sfmt( path, sizeof( path ), "%s\\%s", dir, found.name ) > 0 ) sys_delete_nokeep( path );
    } while ( sys_find_next( handle, &found ) == 0 );
    sys_find_close( handle );
}

void cache_start( void )
{
    const char *temp = sys_getenv( "TEMP" );

    dir_ok = temp && dir_try( temp );
    if ( !dir_ok ) {
        temp = sys_getenv( "TMP" );
        dir_ok = temp && dir_try( temp );
    }
    if ( !dir_ok ) dir_ok = dir_try( sys_program_dir() );
    if ( !dir_ok ) return;
    index_read();
    sweep();
}

void cache_stop( void )
{
    if ( dir_ok && unsaved ) index_write();
    while ( entries ) {
        CENTRY *entry = entries;

        entries = entry->next;
        entry_free( entry );
    }
    held_bytes = 0;
    dir_ok = 0;
}

/* the entries used longest ago dropped until "room" more bytes fit */
static void make_room( uint32_t room )
{
    while ( entries && held_bytes + room > limit_bytes ) {
        CENTRY *entry, *oldest = entries;

        for ( entry = entries; entry; entry = entry->next ) {
            if ( entry->used < oldest->used ) oldest = entry;
        }
        cache_drop( oldest );
    }
}

void cache_store( const char *url, const uint8_t *data, unsigned int len, const char *mime, const char *charset,
                  const char *etag, const char *modified, uint32_t fresh_until )
{
    CENTRY      *entry = cache_find( url );
    char         path[PATH_LEN];

    if ( entry ) cache_drop( entry );
    if ( !dir_ok || len == 0 || len > ENTRY_MOST || len > limit_bytes / 4 ) return;
    make_room( len );
    entry = (CENTRY *)try_alloc( sizeof( *entry ) );
    if ( entry == NULL ) return;
    mem_set( entry, 0, sizeof( *entry ) );
    entry->url = try_dup( url );
    entry->etag = etag && etag[0] ? try_dup( etag ) : NULL;
    entry->modified = modified && modified[0] ? try_dup( modified ) : NULL;
    entry->file = next_file++;
    if ( entry->url == NULL || !file_name( entry->file, path ) || file_store( path, data, len ) != 0 ) {
        /* no memory, or the disk is full or the write failed: nothing is kept */
        entry_free( entry );
        return;
    }
    entry->hash = hash_bytes( url, str_len( url ) );
    entry->size = len;
    entry->stored = stamp_now();
    entry->fresh_until = fresh_until;
    entry->used = use_count++;
    str_cpyn( entry->mime, mime ? mime : "", sizeof( entry->mime ) );
    str_cpyn( entry->charset, charset ? charset : "", sizeof( entry->charset ) );
    entry->next = entries;
    entries = entry;
    held_bytes += len;
    if ( ++unsaved >= WRITE_EVERY ) index_write();
}

void cache_clear( void )
{
    while ( entries ) cache_drop( entries );
    if ( dir_ok ) {
        sweep();
        index_write();
    }
}

void cache_limit( unsigned int kbytes )
{
    if ( kbytes < 256 ) kbytes = 256;
    if ( kbytes > 1024UL * 1024 ) kbytes = 1024UL * 1024;
    limit_bytes = (uint32_t)kbytes * 1024;
    make_room( 0 );
}

unsigned int cache_kbytes( void )
{
    return (unsigned int)( ( held_bytes + 1023 ) / 1024 );
}
