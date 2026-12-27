/*=====================================================================
 * D32DRV.C - make a 32-bit PM-DOS driver file out of two links of
 *            the same driver, for BUILD.CMD (INC\NDRV.INC)
 *
 *     D32DRV <out.sys> <stub.bin> <image0> <image1>
 *
 * <image0> and <image1> are the same D32 driver image, type D32T_DRV,
 * as the linker wrote it at two offsets: 0 and 10000000h.  Every
 * dword that holds an address differs between the two by exactly
 * 10000000h, and nothing else differs at all - which is the check:
 * a byte that differs in any other way stops the build, because it
 * would be a relocation this cannot describe (a 16-bit address, say)
 * and a driver that would run at the wrong place.
 *
 * 10000000h and not something smaller, because a difference that is
 * all in one byte, with no carry into the next, is what makes the
 * scan exact: the three low bytes of an address are the same in both
 * links, so a window that starts one, two or three bytes before an
 * address sees a difference of 10000000h shifted, never 10000000h,
 * and the only window that matches is the address itself.
 *
 * The file written is <stub.bin> (128 bytes, TOOLS\DRVSTUB.ASM), then
 * <image0> with D32H_RELOC and D32H_NRELOC filled in, then the table:
 * one dword per relocation, the offset of the dword from the start of
 * the image.  The kernel adds (where it landed - D32H_BASE) to each
 * (DOS\NDLOAD.INC).
 *
 * THE ZEROS AT THE END are not written.  A C driver's start file,
 * DRV\NDSTART.ASM, ends the image with the eight bytes 'D32END',0,0 in
 * a class linked after the BSS, so that the linker writes the BSS out
 * as zeros to reach them - 37K of TCPIP.SYS.  An image that ends in
 * that mark is cut at the first paragraph boundary after its last byte
 * that is not zero in both links, as D32BIND /T cuts a program, and the
 * header's BSS field takes what the file no longer holds.  The cut
 * never comes before the end of the driver table, which every kernel
 * looks for whole in the file: a table the linker put last in the data
 * ends in fields that are zeros until INIT.  The kernel's
 * loader clears D32H_BSS bytes from the paragraph after the image,
 * where the relocation table was, before the driver's INIT - every
 * kernel that has loaded a driver at all, since the first one - so the
 * driver finds in memory what it found before, but for the mark, which
 * is zeros too.  The field is made to end where the whole image's
 * paragraph ended, plus any BSS the header already had: what stays
 * resident (ND_SIZE, MEM /D's Image) is to the byte what it was.  An
 * image with no mark, or with less than a paragraph to gain, is written
 * whole, as it always was.
 *
 * Says nothing when it works.  Exits 1 when a file is not what it has
 * to be and 2 when one cannot be opened or written.
 *
 * Built with:  wcl386 -q -bt=nt -fe=d32drv.exe d32drv.c
 *=====================================================================*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define D32_HDRLEN  32              /* D32H_SIZE in PMDOS.INC */
#define D32H_VER    4
#define D32H_TYPE   5
#define D32H_BASE   8
#define D32H_ENTRY  12
#define D32H_BSS    16
#define D32H_RELOC  24
#define D32H_NRELOC 28
#define D32T_DRV    1
#define D32_VERSION 1

#define STUB_LEN    128             /* D32_DRVSTUB in PMDOS.INC */
#define STUB_NAME   10              /* DEVH_NAME: where the mark is */
#define DELTA       0x10000000UL    /* the second link's offset */
#define END_MARKLEN 8               /* 'D32END',0,0 - NDSTART.ASM */
#define PARAGRAPH   16              /* where the loader starts the BSS */
#define NDT_VER     4               /* the driver table - INC\NDRV.INC */
#define NDT_LEN     32
#define NDT_DLEN    40              /* a disk driver's table */
#define NDT_DISKVER 2

static uint32_t get32( const uint8_t *at )
{
    return (uint32_t)at[0] | ( (uint32_t)at[1] << 8 ) |
           ( (uint32_t)at[2] << 16 ) | ( (uint32_t)at[3] << 24 );
}

static void put32( uint8_t *at, uint32_t value )
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)( value >> 8 );
    at[2] = (uint8_t)( value >> 16 );
    at[3] = (uint8_t)( value >> 24 );
}

/* the whole of a file, or exit 2 */
static uint8_t *load( const char *path, long *size )
{
    FILE          *file;
    uint8_t       *data;

    file = fopen( path, "rb" );
    if ( file == NULL ) {
        printf( "D32DRV: %s could not be opened\n", path );
        exit( 2 );
    }
    fseek( file, 0L, SEEK_END );
    *size = ftell( file );
    fseek( file, 0L, SEEK_SET );
    data = (uint8_t *)malloc( (size_t)*size + 4 );
    if ( data == NULL || fread( data, 1, (size_t)*size, file ) != (size_t)*size ) {
        printf( "D32DRV: %s could not be read\n", path );
        exit( 2 );
    }
    fclose( file );
    return data;
}

static int is_driver( const uint8_t *data, long size, const char *path )
{
    if ( size < D32_HDRLEN || data[0] != 'C' || data[1] != 'D' ) {
        printf( "D32DRV: %s is not a D32 image\n", path );
        return 0;
    }
    if ( data[D32H_VER] != D32_VERSION || data[D32H_TYPE] != D32T_DRV ) {
        printf( "D32DRV: %s is not a D32 driver image\n", path );
        return 0;
    }
    if ( get32( data + D32H_RELOC ) != 0 || get32( data + D32H_NRELOC ) != 0 ) {
        printf( "D32DRV: %s already has a relocation table\n", path );
        return 0;
    }
    return 1;
}

/* Where the zeros at the end of an image of size bytes begin: the
   first of the bytes in front of the end mark that are zero in both
   links, or size when the image does not end in the mark. */
static long zeros_from( const uint8_t *image0, const uint8_t *image1, long size )
{
    static const uint8_t end_mark[END_MARKLEN] = { 'D', '3', '2', 'E', 'N', 'D', 0, 0 };
    long                 end;

    if ( size < D32_HDRLEN + END_MARKLEN ||
         memcmp( image0 + size - END_MARKLEN, end_mark, END_MARKLEN ) != 0 ||
         memcmp( image1 + size - END_MARKLEN, end_mark, END_MARKLEN ) != 0 ) {
        return size;
    }
    end = size - END_MARKLEN;
    while ( end > D32_HDRLEN && image0[end - 1] == 0 && image1[end - 1] == 0 ) {
        end--;
    }
    return end;
}

/* Where the driver table ends in an image of size bytes.  The kernel
   wants the whole table in the file's part of the image, and the last
   fields of a table are zeros in the file (a disk driver's units until
   INIT, the reserved ones always), so the cut never comes before this.
   A table outside the image is the kernel's to refuse: 0. */
static long table_end( const uint8_t *image0, long size )
{
    uint32_t       at;
    long           end;

    at = get32( image0 + D32H_ENTRY ) - get32( image0 + D32H_BASE );
    if ( at > (uint32_t)size || (uint32_t)size - at < NDT_VER + 2 ) {
        return 0;
    }
    end = (long)at + NDT_LEN;
    if ( image0[at + NDT_VER] == NDT_DISKVER && image0[at + NDT_VER + 1] == 0 ) {
        end = (long)at + NDT_DLEN;
    }
    return end < size ? end : size;
}

static long paragraph_up( long bytes )
{
    return ( bytes + PARAGRAPH - 1 ) & ~(long)( PARAGRAPH - 1 );
}

int main( int argc, char **argv )
{
    uint8_t       *stub, *image0, *image1, *table;
    long           stub_size, size0, size1, at, count, zeros, keep;
    uint32_t       bss, whole;
    FILE          *out;

    if ( argc != 5 ) {
        printf( "usage: D32DRV <out.sys> <stub.bin> <image0> <image1>\n" );
        return 2;
    }

    stub = load( argv[2], &stub_size );
    if ( stub_size != STUB_LEN || memcmp( stub + STUB_NAME, "PMD32DRV", 8 ) != 0 ) {
        printf( "D32DRV: %s is not the driver stub\n", argv[2] );
        return 1;
    }

    image0 = load( argv[3], &size0 );
    image1 = load( argv[4], &size1 );
    if ( !is_driver( image0, size0, argv[3] ) || !is_driver( image1, size1, argv[4] ) ) {
        return 1;
    }
    if ( size0 != size1 ) {
        printf( "D32DRV: %s and %s are not the same length\n", argv[3], argv[4] );
        return 1;
    }
    if ( get32( image1 + D32H_BASE ) - get32( image0 + D32H_BASE ) != DELTA ) {
        printf( "D32DRV: %s and %s are not linked 10000000h apart\n", argv[3], argv[4] );
        return 1;
    }

    /* THE SCAN.  A dword that moved by the delta is a relocation; a
     * byte that differs any other way is a file this cannot describe. */
    table = (uint8_t *)malloc( (size_t)size0 + 4 );
    if ( table == NULL ) {
        printf( "D32DRV: out of memory\n" );
        return 2;
    }
    count = 0;
    at = 0;
    while ( at < size0 ) {
        if ( at + 4 <= size0 && get32( image1 + at ) - get32( image0 + at ) == DELTA ) {
            if ( at < D32H_BASE || ( at > D32H_ENTRY && at < D32_HDRLEN ) ) {
                printf( "D32DRV: %s has an address in its header at %ld\n", argv[3], at );
                return 1;
            }
            put32( table + count * 4, (uint32_t)at );
            count++;
            at += 4;
        } else if ( image0[at] != image1[at] ) {
            printf( "D32DRV: %s and %s differ at byte %ld, and not by a relocation\n",
                    argv[3], argv[4], at );
            return 1;
        } else {
            at++;
        }
    }
    if ( count < 2 ) {
        printf( "D32DRV: %s has no relocations: not a D32_DRVHEAD image\n", argv[3] );
        return 1;
    }

    /* THE ZEROS AT THE END (see the top).  No relocation is among them:
     * an address's high byte is never the same in the two links. */
    keep = size0;
    zeros = zeros_from( image0, image1, size0 );
    if ( zeros < table_end( image0, size0 ) ) {
        zeros = table_end( image0, size0 );
    }
    if ( paragraph_up( zeros ) < size0 ) {
        keep = paragraph_up( zeros );
        whole = (uint32_t)paragraph_up( size0 );
        bss = get32( image0 + D32H_BSS );
        if ( bss > 0xFFFFFFFFUL - whole ) {
            printf( "D32DRV: %s has a BSS field too large\n", argv[3] );
            return 1;
        }
        put32( image0 + D32H_BSS, whole + bss - (uint32_t)keep );
        memset( image0 + zeros, 0, (size_t)( keep - zeros ) );  /* the mark,
                                                    if the paragraph reaches it */
    }

    /* the header says where the table is: right after the image */
    put32( image0 + D32H_RELOC, (uint32_t)keep );
    put32( image0 + D32H_NRELOC, (uint32_t)count );

    out = fopen( argv[1], "wb" );
    if ( out == NULL ) {
        printf( "D32DRV: %s could not be written\n", argv[1] );
        return 2;
    }
    if ( fwrite( stub, 1, STUB_LEN, out ) != STUB_LEN ||
         fwrite( image0, 1, (size_t)keep, out ) != (size_t)keep ||
         fwrite( table, 1, (size_t)( count * 4 ), out ) != (size_t)( count * 4 ) ||
         fclose( out ) != 0 ) {
        printf( "D32DRV: %s could not be written\n", argv[1] );
        return 2;
    }
    return 0;
}
