/*
 * TEXT.C - a page as lines of text, and reading what the ROMs say.
 *
 * EVERY PAGE IS BUILT AS TEXT FIRST, whoever it is for: the window on
 * the screen shows the lines and the report writes them, so the two
 * cannot disagree, and a page is one routine that knows nothing about
 * either.  A line that could not be stored for want of memory sets
 * "failed", and what there is of the page is still shown.
 *
 * THE ROMs are read into a buffer with 21h/F1h AL=20h and searched
 * there.  What is looked for is what MSD looks for: a maker's name, a
 * string with a version number in it, and the latest thing that reads
 * as a date.
 */
#include "pmd.h"

void tx_init( TEXT *text )
{
    mem_set( text, 0, sizeof( *text ) );
}

void tx_free( TEXT *text )
{
    int index;

    for ( index = 0; index < text->count; index++ ) {
        xfree( text->line[index] );
    }
    xfree( text->line );
    mem_set( text, 0, sizeof( *text ) );
}

void tx_add( TEXT *text, const char *line )
{
    char **grown, *copy;
    unsigned int len = str_len( line );
    int cap;

    while ( len && line[len - 1] == ' ' ) {     /* nothing ends in blanks */
        len--;
    }
    if ( text->count == text->cap ) {
        cap = text->cap ? text->cap * 2 : 32;
        grown = (char **)try_alloc( (unsigned int)cap * sizeof( char * ) );
        if ( grown == NULL ) {
            text->failed = 1;
            return;
        }
        if ( text->count ) {
            mem_cpy( grown, text->line, (unsigned int)text->count * sizeof( char * ) );
        }
        xfree( text->line );
        text->line = grown;
        text->cap = cap;
    }
    copy = (char *)try_alloc( len + 1 );
    if ( copy == NULL ) {
        text->failed = 1;
        return;
    }
    mem_cpy( copy, line, len );
    copy[len] = 0;
    text->line[text->count++] = copy;
}

void __cdecl tx_addf( TEXT *text, const char *fmt, ... )
{
    char line[200];

    vfmt( line, sizeof( line ), fmt, VA_START( fmt ) );
    tx_add( text, line );
}

int tx_width( const TEXT *text )
{
    int index, width = 0, len;

    for ( index = 0; index < text->count; index++ ) {
        len = (int)str_len( text->line[index] );
        if ( len > width ) {
            width = len;
        }
    }
    return width;
}

void tx_field( TEXT *text, int label_width, const char *label, const char *value )
{
    tx_addf( text, "%*s%s", label_width, label, value );
}

void __cdecl tx_fieldf( TEXT *text, int label_width, const char *label, const char *fmt, ... )
{
    char value[160];

    vfmt( value, sizeof( value ), fmt, VA_START( fmt ) );
    tx_field( text, label_width, label, value );
}

/* ------------------------------------------------------------------ */
/* the ROMs                                                            */
/* ------------------------------------------------------------------ */

uint8_t *rom_load( uint32_t addr, unsigned int len )
{
    uint8_t *rom = (uint8_t *)try_alloc( len + 1 );
    unsigned int done, part;

    if ( rom == NULL ) {
        return NULL;
    }
    for ( done = 0; done < len; done += part ) {
        part = len - done > 0x4000 ? 0x4000 : len - done;
        sys_peek( addr + done, rom + done, part );
    }
    rom[len] = 0;
    return rom;
}

static int is_letter( int ch )
{
    ch = ch_upper( ch );
    return ch >= 'A' && ch <= 'Z';
}

/* "name" at rom[pos], in either case and whole before "end", standing
   as a word of its own - "ATI" is not in "compatible" - and not the
   first word of "IBM compatible", which every clone's BIOS says of
   itself */
static int name_at( const uint8_t *rom, unsigned int len, unsigned int pos, unsigned int end,
                    const char *name, unsigned int nlen )
{
    unsigned int at;

    if ( pos + nlen > end ) {
        return 0;
    }
    for ( at = 1; at < nlen && ch_upper( rom[pos + at] ) == ch_upper( name[at] ); at++ ) {
    }
    return at == nlen
           && (pos == 0 || !is_letter( rom[pos - 1] ))
           && (pos + nlen >= len || !is_letter( rom[pos + nlen] ))
           && (pos + nlen + 11 > len || mem_ifind( rom + pos + nlen, 11, " compatible" ) != 0);
}

#define ROM_GROUP   64          /* names tried in one pass: the longest
                                   list, the computers, has 50 */

/* One pass over the ROM for up to ROM_GROUP names: the lowest index
   found, or -1; *count is how many of the names it took. */
static int find_group( const uint8_t *rom, unsigned int len, const char *const *names, int *count )
{
    uint8_t starts[256];        /* a name begins with this byte */
    unsigned int nlen[ROM_GROUP], pos, block, end;
    int index, best = -1, ch;

    mem_set( starts, 0, sizeof( starts ) );
    for ( *count = 0; *count < ROM_GROUP && names[*count]; (*count)++ ) {
        nlen[*count] = str_len( names[*count] );
        starts[ch_upper( names[*count][0] )] = 1;
        starts[ch_lower( names[*count][0] )] = 1;
    }
    for ( pos = 0; pos < len && best != 0; pos++ ) {
        if ( !starts[rom[pos]] ) {
            continue;
        }
        ch = ch_upper( rom[pos] );
        block = pos & ~0xFFFu;
        end = len - block > 0x200 ? block + 0x200 : len;
        for ( index = 0; index < (best < 0 ? *count : best); index++ ) {
            if ( ch_upper( names[index][0] ) == ch
                 && name_at( rom, len, pos, nlen[index] > 3 ? len : end, names[index], nlen[index] ) ) {
                best = index;
                break;
            }
        }
    }
    return best;
}

/* The first name of the list that the ROM has.  A short name - three
   letters or fewer, "AMI" - turns up by chance in 64K of code, so it is
   believed only in the first 512 bytes of a 4K block, where a BIOS
   keeps its copyright lines.  A long one is believed anywhere.  THE ROM
   IS GONE THROUGH ONCE FOR THE WHOLE LIST, a table of first letters
   passing over every byte no name starts with; a search of the whole
   ROM for each name in turn, a call a byte, was nearly all of PMD's
   start. */
int rom_find_name( const uint8_t *rom, unsigned int len, const char *const *names )
{
    int base, count, best;

    for ( base = 0; names[base]; base += count ) {
        best = find_group( rom, len, names + base, &count );
        if ( best >= 0 ) {
            return base + best;
        }
    }
    return -1;
}

static int printable( int ch )
{
    return ch >= ' ' && ch <= 126 && ch != '$';
}

static int is_digit( int ch )
{
    return ch >= '0' && ch <= '9';
}

/* does this text call itself a version: Ver, Rev, Rel, or a v and a
   digit */
static int names_version( const uint8_t *text, unsigned int len )
{
    unsigned int pos;

    if ( mem_ifind( text, len, "Ver" ) >= 0 || mem_ifind( text, len, "Rev" ) >= 0
         || mem_ifind( text, len, "Rel" ) >= 0 ) {
        return 1;
    }
    for ( pos = 0; pos + 1 < len; pos++ ) {
        if ( ch_upper( text[pos] ) != 'V' ) {
            continue;
        }
        if ( is_digit( text[pos + 1] )
             || (text[pos + 1] == ' ' && pos + 2 < len && is_digit( text[pos + 2] )) ) {
            return 1;
        }
    }
    return 0;
}

/* Up to three version strings, found as MSD 2.11 finds them (measured
   on 86Box and QEMU ROMs): at each full stop with a digit on each side
   of it, the readable text from 40 bytes before the stop, or from where
   the text starts if that is nearer, to where the text ends, 49
   characters at most - kept if the part before the stop says Ver, Rev
   or Rel or has a v and a digit.  A string with two such stops
   ("v1.1.5") is quoted twice, and a BIOS that says the same thing twice
   is quoted twice.  Returns how many. */
#define VERSION_LONGEST 49      /* characters MSD shows of one: Diamond's
                                   "...(c) Diamond Multimedi", 3dfx's
                                   "...-SD Copyright" */

int rom_versions( const uint8_t *rom, unsigned int len, char found[3][64] )
{
    unsigned int pos, start, end, count;
    int have = 0;

    found[0][0] = found[1][0] = found[2][0] = 0;
    for ( pos = 1; pos + 1 < len && have < 3; pos++ ) {
        if ( rom[pos] != '.' || !is_digit( rom[pos - 1] ) || !is_digit( rom[pos + 1] ) ) {
            continue;
        }
        for ( start = pos; start > 0 && pos - start < 40 && printable( rom[start - 1] ); start-- ) {
        }
        if ( !names_version( rom + start, pos - start ) ) {
            continue;
        }
        for ( end = pos; end < len && printable( rom[end] ); end++ ) {
        }
        while ( start < end && rom[start] == ' ' ) {
            start++;
        }
        if ( end - start > VERSION_LONGEST ) {
            end = start + VERSION_LONGEST;
        }
        while ( end > start && rom[end - 1] == ' ' ) {
            end--;
        }
        count = end - start;
        mem_cpy( found[have], rom + start, count );
        found[have][count] = 0;
        have++;
    }
    return have;
}

/* two characters of a date as a number, a blank counting as 0 */
static unsigned int date_part( const uint8_t *text )
{
    unsigned int tens = text[0] == ' ' ? 0 : (unsigned int)(text[0] - '0');
    unsigned int ones = text[1] == ' ' ? 0 : (unsigned int)(text[1] - '0');

    return tens * 10 + ones;
}

/* The latest "mm/dd/yy" there is, chosen as MSD 2.11 chooses it: a
   blank may stand for the first digit of the month and for the last of
   the year (" 3/23/93", "94/11/7 "), and dates are compared on the two
   digits of the year as they stand - 99 is later than 20 - then the
   month and the day.  A blank first is shown as 0, a blank last is
   left off. */
int rom_date( const uint8_t *rom, unsigned int len, char *date )
{
    unsigned int pos, best = 0, stamp;
    int found = 0;

    date[0] = 0;
    for ( pos = 2; pos + 6 <= len; pos++ ) {
        if ( rom[pos] != '/' || rom[pos + 3] != '/' ) {
            continue;
        }
        if ( !(is_digit( rom[pos - 2] ) || rom[pos - 2] == ' ') || !is_digit( rom[pos - 1] )
             || !is_digit( rom[pos + 1] ) || !is_digit( rom[pos + 2] ) || !is_digit( rom[pos + 4] )
             || !(is_digit( rom[pos + 5] ) || rom[pos + 5] == ' ') ) {
            continue;
        }
        stamp = date_part( rom + pos + 4 ) * 10000 + date_part( rom + pos - 2 ) * 100
                + date_part( rom + pos + 1 );
        if ( !found || stamp > best ) {
            found = 1;
            best = stamp;
            mem_cpy( date, rom + pos - 2, 8 );
            date[8] = 0;
        }
    }
    if ( found ) {
        if ( date[0] == ' ' ) {
            date[0] = '0';
        }
        if ( date[7] == ' ' ) {
            date[7] = 0;
        }
    }
    return found;
}

static int in_string( int ch )
{
    return (ch >= ' ' && ch <= 126 && ch != '$' && ch != '@') || ch == '\r' || ch == '\n'
           || ch == '\t';
}

/* The readable text round rom[at], for the browser: back to where it
   starts - 192 bytes at most - and on to where it ends, 240 at most,
   with the blank space at either end left off. */
unsigned int rom_string( const uint8_t *rom, unsigned int len, unsigned int at, unsigned int *length )
{
    unsigned int start = at, end = at;

    while ( start > 0 && at - start < 192 && in_string( rom[start - 1] ) ) {
        start--;
    }
    while ( start < at && (rom[start] <= ' ') ) {
        start++;
    }
    while ( end < len && end - start < 240 && in_string( rom[end] ) ) {
        end++;
    }
    while ( end > start && rom[end - 1] <= ' ' ) {
        end--;
    }
    *length = end - start;
    return start;
}
