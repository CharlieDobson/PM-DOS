/*=====================================================================
 * D32BIND.C - put an MS-DOS program in front of a D32 image, for
 *             BUILD.CMD
 *
 *     D32BIND <program> <stub>
 *
 * <program> is a D32 image as the linker wrote it: 'CD' at byte zero.
 * It is rewritten in place as <stub>, a little padding, and the
 * image, with the image's offset in the dword at 3Ch of the stub's MZ
 * header.  Real MS-DOS then runs the stub; PM-DOS follows 3Ch, finds
 * 'CD' and loads what is there (d32_find and exec_load, INT21.INC).
 *
 * <stub> is TOOLS\D32STUB.EXE for every command that ships - it prints
 * one sentence and ends - or a 16-bit .EXE of the program's own, for
 * one that is to run on both systems.
 *
 * A <program> that already has a stub gets the new one in its place,
 * so binding twice is harmless.
 *
 *     D32BIND <program> <stub> /T
 *
 * also takes the zeros off the end of the image.  A C program's start-up
 * file ends the image with the eight bytes 'D32END',0,0 in a segment
 * linked after the BSS, so the linker writes the BSS out as zeros to
 * reach them: a hundred kilobytes of nothing in the largest command,
 * read off the disk at every start.  With /T an image that ends in that
 * mark loses the mark and every zero byte in front of it, and the count
 * goes on the header's BSS field, which the kernel clears after it has
 * read the file and starts the heap behind (exec_load).  What the
 * program finds in memory is what it found before, but for the six
 * letters, which are zeros too.  An image with no mark is left alone.
 * NOT for a program that looks for something behind its own image in
 * its own file: QBRUN.EXE's program is appended there.
 *
 *     D32BIND <program> <stub> /S:<size>
 *
 * sets the stack the program asks PM-DOS for: the header's stack field,
 * which divides the room above the program between its heap and its
 * stack (exec_load).  <size> is in bytes, or has K or M behind it:
 * /S:512K.  A start-up file puts 64K there, and the linker for Open
 * Watcom has no way to say otherwise; a program that calls itself
 * deeply, or keeps large arrays on the stack, says so here.  From 4K
 * to 1024M, rounded up to 16 bytes.  /T and /S: may both be given, in
 * either order.
 *
 * TWO THINGS ARE MADE TRUE HERE, because the kernel depends on both:
 *
 *   - The stub's fixup table starts at 40h or later.  That is what
 *     says an MZ header HAS a 3Ch; a linker that puts the table at
 *     1Ch or 1Eh has fixups, or nothing in particular, where the
 *     dword would go.  Such a table is moved to 40h - inside the
 *     header it has when there is room, so that nothing behind it
 *     shifts, and into a longer header when there is not.
 *
 *   - The image starts on a paragraph and its 32-byte header does not
 *     cross a 512-byte boundary, so the header is whole in one
 *     cluster whatever the disk's cluster size.
 *
 * Says nothing when it works.  Exits 1 when a file is not what it has
 * to be and 2 when one cannot be opened or written.
 *
 * Built with:  wcl386 -q -bt=nt -fe=d32bind.exe d32bind.c
 *=====================================================================*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define MZ_CBLP     0x02        /* bytes used in the last page */
#define MZ_CP       0x04        /* pages of 512, last included */
#define MZ_CRLC     0x06        /* fixups */
#define MZ_CPARHDR  0x08        /* header, in paragraphs */
#define MZ_LFARLC   0x18        /* where the fixup table is */
#define MZ_FIXED    0x1C        /* the fields every MZ header has */
#define MZ_LFANEW   0x3C        /* where the newer header is */
#define MZ_NEWHDR   0x40        /* a header that has that field */

#define D32_HDRLEN  32          /* D32H_SIZE in PMDOS.INC */
#define D32H_BSS    16          /* dd - bytes to zero after the image */
#define D32H_STACK  20          /* dd - the stack the program asks for */
#define END_MARKLEN 8           /* 'D32END',0,0 - DOSINT.ASM's last segment */

#define STACK_MIN   0x1000UL        /* what the kernel gives whatever is asked */
#define STACK_MAX   0x40000000UL

static uint16_t get16( const uint8_t *at )
{
    return (uint16_t)( at[0] | ( at[1] << 8 ) );
}

static uint32_t get32( const uint8_t *at )
{
    return (uint32_t)get16( at ) | ( (uint32_t)get16( at + 2 ) << 16 );
}

static void put16( uint8_t *at, uint16_t value )
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)( value >> 8 );
}

static void put32( uint8_t *at, uint32_t value )
{
    put16( at, (uint16_t)( value & 0xFFFFUL ) );
    put16( at + 2, (uint16_t)( value >> 16 ) );
}

/* the whole of a file, or exit 2 */
static uint8_t *load( const char *path, long *size )
{
    FILE          *file;
    uint8_t       *data;

    file = fopen( path, "rb" );
    if ( file == NULL ) {
        printf( "D32BIND: %s could not be opened\n", path );
        exit( 2 );
    }
    fseek( file, 0L, SEEK_END );
    *size = ftell( file );
    fseek( file, 0L, SEEK_SET );
    data = (uint8_t *)malloc( (size_t)*size + 1 );
    if ( data == NULL || fread( data, 1, (size_t)*size, file ) != (size_t)*size ) {
        printf( "D32BIND: %s could not be read\n", path );
        exit( 2 );
    }
    fclose( file );
    return data;
}

static int is_mz( const uint8_t *data, long size )
{
    return size >= MZ_FIXED &&
           ( ( data[0] == 'M' && data[1] == 'Z' ) || ( data[0] == 'Z' && data[1] == 'M' ) );
}

/* where a file's D32 image starts: 0, what 3Ch says, or -1 for none */
static long image_at( const uint8_t *data, long size )
{
    uint32_t offset;

    if ( size >= D32_HDRLEN && data[0] == 'C' && data[1] == 'D' ) {
        return 0;
    }
    if ( is_mz( data, size ) && size >= MZ_NEWHDR + D32_HDRLEN && get16( data + MZ_LFARLC ) >= MZ_NEWHDR ) {
        offset = get32( data + MZ_LFANEW );
        if ( offset >= MZ_NEWHDR && offset <= (uint32_t)( size - D32_HDRLEN ) &&
             data[offset] == 'C' && data[offset + 1] == 'D' ) {
            return (long)offset;
        }
    }
    return -1;
}

/* /T: an image of size bytes that ends in the mark loses the mark and
   the zeros in front of it to its header's BSS field.  The new size. */
static long trim_zeros( uint8_t *image, long size )
{
    static const uint8_t end_mark[END_MARKLEN] = { 'D', '3', '2', 'E', 'N', 'D', 0, 0 };
    long                 end;

    if ( size < D32_HDRLEN + END_MARKLEN ||
         memcmp( image + size - END_MARKLEN, end_mark, END_MARKLEN ) != 0 ) {
        return size;
    }
    end = size - END_MARKLEN;
    while ( end > D32_HDRLEN && image[end - 1] == 0 ) {
        end--;
    }
    put32( image + D32H_BSS, get32( image + D32H_BSS ) + (uint32_t)( size - end ) );
    return end;
}

/* /S:'s size: digits, then nothing, K or M.  The bytes, rounded up to
   16, or 0 when the text is not a size from STACK_MIN to STACK_MAX. */
static uint32_t stack_size( const char *text )
{
    unsigned long  value = 0;
    unsigned long  digit;

    if ( *text < '0' || *text > '9' ) {
        return 0;
    }
    while ( *text >= '0' && *text <= '9' ) {
        digit = (unsigned long)( *text - '0' );
        if ( value > ( STACK_MAX - digit ) / 10 ) {
            return 0;
        }
        value = value * 10 + digit;
        text++;
    }
    if ( *text == 'K' || *text == 'k' ) {
        if ( value > STACK_MAX / 1024 ) {
            return 0;
        }
        value *= 1024;
        text++;
    } else if ( *text == 'M' || *text == 'm' ) {
        if ( value > STACK_MAX / ( 1024UL * 1024UL ) ) {
            return 0;
        }
        value *= 1024UL * 1024UL;
        text++;
    }
    if ( *text != '\0' || value < STACK_MIN || value > STACK_MAX ) {
        return 0;
    }
    return (uint32_t)( ( value + 15 ) & ~15UL );
}

int main( int argc, char **argv )
{
    uint8_t       *program, *stub, *front;
    long           program_size, stub_size, image_start, front_size, image_offset, image_size;
    uint32_t       header, new_header, table, fixups, declared, pointed;
    uint32_t       stack = 0;
    int            trim = 0;
    int            arg;
    FILE          *out;

    for ( arg = 3; arg < argc; arg++ ) {
        if ( strcmp( argv[arg], "/T" ) == 0 || strcmp( argv[arg], "/t" ) == 0 ) {
            trim = 1;
        } else if ( ( strncmp( argv[arg], "/S:", 3 ) == 0 || strncmp( argv[arg], "/s:", 3 ) == 0 ) ) {
            stack = stack_size( argv[arg] + 3 );
            if ( stack == 0 ) {
                printf( "D32BIND: the stack size must be from 4K to 1024M\n" );
                return 2;
            }
        } else {
            break;
        }
    }
    if ( argc < 3 || arg < argc ) {
        printf( "usage: D32BIND <program> <stub> [/T] [/S:<size>]\n" );
        return 2;
    }

    program = load( argv[1], &program_size );
    image_start = image_at( program, program_size );
    if ( image_start < 0 ) {
        printf( "D32BIND: %s is not a D32 image\n", argv[1] );
        return 1;
    }
    image_size = program_size - image_start;
    if ( trim ) {
        image_size = trim_zeros( program + image_start, image_size );
    }
    if ( stack != 0 ) {
        put32( program + image_start + D32H_STACK, stack );
    }

    stub = load( argv[2], &stub_size );
    if ( !is_mz( stub, stub_size ) ) {
        printf( "D32BIND: %s is not an MS-DOS .EXE\n", argv[2] );
        return 1;
    }
    header = (uint32_t)get16( stub + MZ_CPARHDR ) * 16;
    table  = get16( stub + MZ_LFARLC );
    fixups = get16( stub + MZ_CRLC );
    if ( header < MZ_FIXED || header > (uint32_t)stub_size || table + fixups * 4 > (uint32_t)stub_size ) {
        printf( "D32BIND: the MZ header of %s does not describe the file\n", argv[2] );
        return 1;
    }
    if ( table >= MZ_NEWHDR && stub_size >= MZ_NEWHDR ) {
        pointed = get32( stub + MZ_LFANEW );
        if ( pointed >= MZ_NEWHDR && pointed < (uint32_t)stub_size ) {
            printf( "D32BIND: %s already has a header at the offset in 3Ch\n", argv[2] );
            return 1;
        }
    }

    /* the stub, with a header that has a 3Ch */
    new_header = header;
    if ( table < MZ_NEWHDR || header < MZ_NEWHDR ) {
        if ( header < MZ_NEWHDR + fixups * 4 ) {
            new_header = ( MZ_NEWHDR + fixups * 4 + 15 ) & ~15UL;
        }
    }
    front_size = (long)( new_header + ( (uint32_t)stub_size - header ) );
    front = (uint8_t *)calloc( (size_t)front_size + 1, 1 );
    if ( front == NULL ) {
        printf( "D32BIND: out of memory\n" );
        return 2;
    }
    if ( table >= MZ_NEWHDR && header >= MZ_NEWHDR ) {
        memcpy( front, stub, (size_t)stub_size );
    } else {
        memcpy( front, stub, MZ_FIXED );
        memcpy( front + MZ_NEWHDR, stub + table, (size_t)( fixups * 4 ) );
        memcpy( front + new_header, stub + header, (size_t)( (uint32_t)stub_size - header ) );
        put16( front + MZ_LFARLC, MZ_NEWHDR );
        if ( new_header != header ) {
            declared = (uint32_t)get16( stub + MZ_CP ) * 512;
            if ( get16( stub + MZ_CBLP ) != 0 ) {
                declared -= 512 - get16( stub + MZ_CBLP );
            }
            if ( declared < header ) {
                printf( "D32BIND: the MZ header of %s does not describe the file\n", argv[2] );
                return 1;
            }
            declared += new_header - header;
            put16( front + MZ_CPARHDR, (uint16_t)( new_header / 16 ) );
            put16( front + MZ_CBLP, (uint16_t)( declared % 512 ) );
            put16( front + MZ_CP, (uint16_t)( ( declared + 511 ) / 512 ) );
        }
    }

    /* where the image goes: a paragraph, and its header in one sector */
    image_offset = ( front_size + 15 ) & ~15L;
    if ( image_offset % 512 > 512 - D32_HDRLEN ) {
        image_offset = ( image_offset + 511 ) & ~511L;
    }
    put32( front + MZ_LFANEW, (uint32_t)image_offset );

    out = fopen( argv[1], "wb" );
    if ( out == NULL ) {
        printf( "D32BIND: %s could not be written\n", argv[1] );
        return 2;
    }
    if ( fwrite( front, 1, (size_t)front_size, out ) != (size_t)front_size ) {
        printf( "D32BIND: %s could not be written\n", argv[1] );
        return 2;
    }
    while ( front_size < image_offset ) {
        fputc( 0, out );
        front_size++;
    }
    if ( fwrite( program + image_start, 1, (size_t)image_size, out )
             != (size_t)image_size || fclose( out ) != 0 ) {
        printf( "D32BIND: %s could not be written\n", argv[1] );
        return 2;
    }
    return 0;
}
