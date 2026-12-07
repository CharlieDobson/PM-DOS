/*
 * ARCICON.C - the list's icons on the graphics screen: the DOS build's
 * ARCICON.CPP, art and all.
 *
 * Each icon is sixteen strings of eight characters, one to a pixel: '.'
 * is transparent (the row's own background shows through, so an icon
 * sits right on a highlighted row) and a hex digit is one of the sixteen
 * EGA colours.  They go in the MARK COLUMN, which every row leaves blank
 * for the '*': the icons cost no columns, and the text screen never asks
 * for them.  The archive formats are one parcel in different colours -
 * blue .ZIP, magenta .RAR, green .7Z, cyan .CAB, red for a COMPRESS.EXE
 * file - so the eye sorts the list by hue without reading it.
 */
#include "xarc.h"

/*---- A page with a folded corner: the "some other file" icon -------------- */
static const char *const ART_FILE[16] = {
    "........",
    "........",
    ".8888...",
    ".8FF88..",
    ".8FFF788",
    ".8FFFFF8",
    ".8F888F8",
    ".8FFFFF8",
    ".8F888F8",
    ".8FFFFF8",
    ".8F888F8",
    ".8FFFFF8",
    ".8FFFFF8",
    ".8888888",
    "........",
    "........"
};

/*---- The same page with blue ruling: text ---------------------------------*/
static const char *const ART_TEXT[16] = {
    "........",
    "........",
    ".8888...",
    ".8FF88..",
    ".8FFF788",
    ".8FFFFF8",
    ".8F111F8",
    ".8FFFFF8",
    ".8F111F8",
    ".8FFFFF8",
    ".8F111F8",
    ".8FFFFF8",
    ".8F11FF8",
    ".8888888",
    "........",
    "........"
};

/*---- A window with a title bar: a program ---------------------------------*/
static const char *const ART_PROGRAM[16] = {
    "........",
    "........",
    "........",
    ".8888888",
    ".8CCCCC8",
    ".8888888",
    ".8FFFFF8",
    ".8FF8FF8",
    ".8F888F8",
    ".8FF8FF8",
    ".8FFFFF8",
    ".8FFFFF8",
    ".8888888",
    "........",
    "........",
    "........"
};

/*---- A folder with a tab ---------------------------------------------------*/
static const char *const ART_FOLDER[16] = {
    "........",
    "........",
    "........",
    ".66.....",
    ".6EE666.",
    ".6EEEEE6",
    ".6EEEEE6",
    ".6EEEEE6",
    ".6EEEEE6",
    ".6EEEEE6",
    ".6EEEEE6",
    ".6EEEEE6",
    ".6666666",
    "........",
    "........",
    "........"
};

/*---- The way out of a folder ----------------------------------------------*/
static const char *const ART_UP[16] = {
    "........",
    "........",
    "........",
    "........",
    "...BB...",
    "..BBBB..",
    ".BBBBBB.",
    "BBBBBBBB",
    "...BB...",
    "...BB...",
    "...BB...",
    "...BB...",
    "........",
    "........",
    "........",
    "........"
};

/*---- A drive, with a light on it ------------------------------------------*/
static const char *const ART_DRIVE[16] = {
    "........",
    "........",
    "........",
    "........",
    ".8888888",
    ".8777778",
    ".8700078",
    ".8777778",
    ".877777A",
    ".8888888",
    "........",
    "........",
    "........",
    "........",
    "........",
    "........"
};

/*---- A floppy: a disk image -----------------------------------------------*/
static const char *const ART_IMAGE[16] = {
    "........",
    "........",
    ".8888888",
    ".87FFF78",
    ".87F0F78",
    ".87FFF78",
    ".8777778",
    ".8777778",
    ".87FFFF8",
    ".87FFFF8",
    ".87FFFF8",
    ".8888888",
    "........",
    "........",
    "........",
    "........"
};

/*---- Parcels with a strap, one hue per format ------------------------------
 * The shape is the same for all of them on purpose: they are all archives,
 * and it is the COLOUR that says which - blue for .ZIP, magenta for .RAR,
 * green for .7Z, cyan for .CAB, red for a COMPRESS.EXE file (SETUP.EX_) -
 * so the eye sorts the list by hue without reading it.
 *---------------------------------------------------------------------------*/
static const char *const ART_ZIP[16] = {
    "........",
    "........",
    "........",
    "..1111..",
    ".199991.",
    ".199991.",
    ".111111.",
    ".1EEEE1.",
    ".111111.",
    ".199991.",
    ".199991.",
    ".199991.",
    "..1111..",
    "........",
    "........",
    "........"
};

static const char *const ART_RAR[16] = {
    "........",
    "........",
    "........",
    "..5555..",
    ".5DDDD5.",
    ".5DDDD5.",
    ".555555.",
    ".5EEEE5.",
    ".555555.",
    ".5DDDD5.",
    ".5DDDD5.",
    ".5DDDD5.",
    "..5555..",
    "........",
    "........",
    "........"
};

static const char *const ART_7Z[16] = {
    "........",
    "........",
    "........",
    "..2222..",
    ".2AAAA2.",
    ".2AAAA2.",
    ".222222.",
    ".2EEEE2.",
    ".222222.",
    ".2AAAA2.",
    ".2AAAA2.",
    ".2AAAA2.",
    "..2222..",
    "........",
    "........",
    "........"
};

static const char *const ART_CAB[16] = {
    "........",
    "........",
    "........",
    "..3333..",
    ".3BBBB3.",
    ".3BBBB3.",
    ".333333.",
    ".3EEEE3.",
    ".333333.",
    ".3BBBB3.",
    ".3BBBB3.",
    ".3BBBB3.",
    "..3333..",
    "........",
    "........",
    "........"
};

static const char *const ART_MSLZ[16] = {
    "........",
    "........",
    "........",
    "..4444..",
    ".4CCCC4.",
    ".4CCCC4.",
    ".444444.",
    ".4EEEE4.",
    ".444444.",
    ".4CCCC4.",
    ".4CCCC4.",
    ".4CCCC4.",
    "..4444..",
    "........",
    "........",
    "........"
};

/*---- A tick: this row is marked -------------------------------------------*/
static const char *const ART_MARK[16] = {
    "........",
    "........",
    "........",
    "........",
    "......AA",
    ".....AA.",
    "....AA..",
    "A...AA..",
    "AA.AA...",
    ".AAAA...",
    "..AA....",
    "........",
    "........",
    "........",
    "........",
    "........"
};

/*---- Registration ----------------------------------------------------------*/

static int s_up = ICON_NONE, s_drive = ICON_NONE, s_folder = ICON_NONE;
static int s_file = ICON_NONE, s_text = ICON_NONE, s_prog = ICON_NONE;
static int s_mark = ICON_NONE, s_zip = ICON_NONE, s_rar = ICON_NONE;
static int s_7z = ICON_NONE, s_cab = ICON_NONE, s_mslz = ICON_NONE;
static int s_image = ICON_NONE;

void icons_register( void )
{
    s_up     = df_icon_register( ART_UP,      16 );
    s_drive  = df_icon_register( ART_DRIVE,   16 );
    s_folder = df_icon_register( ART_FOLDER,  16 );
    s_file   = df_icon_register( ART_FILE,    16 );
    s_text   = df_icon_register( ART_TEXT,    16 );
    s_prog   = df_icon_register( ART_PROGRAM, 16 );
    s_mark   = df_icon_register( ART_MARK,    16 );
    s_zip    = df_icon_register( ART_ZIP,     16 );
    s_rar    = df_icon_register( ART_RAR,     16 );
    s_7z     = df_icon_register( ART_7Z,      16 );
    s_cab    = df_icon_register( ART_CAB,     16 );
    s_mslz   = df_icon_register( ART_MSLZ,    16 );
    s_image  = df_icon_register( ART_IMAGE,   16 );
}

int icon_up( void )      { return s_up; }
int icon_drive( void )   { return s_drive; }
int icon_folder( void )  { return s_folder; }
int icon_file( void )    { return s_file; }
int icon_mark( void )    { return s_mark; }

/*---- What a file is, by its name -------------------------------------------
 * One list answers both questions about a file: the icon its row gets, and
 * what Enter does with it - opens it as an archive, shows it as text, or
 * offers to extract it - so the picture and the action cannot disagree.
 * .BAT is the one row with two different answers: a program to look at, and
 * a text to read.  .EXE is not opened: a self-extractor would open, but so
 * does every other program, and File > Browse Into is there for those.  A
 * name with no extension at all - README, MAKEFILE - is nearly always text,
 * and gets the plain page.
 *
 * The extension is the last component's: a dot in a folder name (V1.2\README)
 * says nothing about the file.
 *---------------------------------------------------------------------------*/
#define FK_OTHER    0           /* Enter offers to extract it */
#define FK_ARCHIVE  1           /* Enter opens it             */
#define FK_TEXT     2           /* Enter shows it             */

static const struct {
    const char *ext;
    const int  *icon;
    int         kind;
} kinds[] = {
    { ".7Z",  &s_7z,    FK_ARCHIVE }, { ".ZIP", &s_zip,   FK_ARCHIVE },
    { ".RAR", &s_rar,   FK_ARCHIVE }, { ".CAB", &s_cab,   FK_ARCHIVE },
    { ".IMZ", &s_image, FK_ARCHIVE }, { ".IMG", &s_image, FK_ARCHIVE },
    { ".IMA", &s_image, FK_ARCHIVE }, { ".DSK", &s_image, FK_ARCHIVE },
    { ".EXE", &s_prog,  FK_OTHER },   { ".COM", &s_prog,  FK_OTHER },
    { ".DLL", &s_prog,  FK_OTHER },   { ".BAT", &s_prog,  FK_TEXT },
    { ".TXT", &s_text,  FK_TEXT },    { ".DOC", &s_text,  FK_TEXT },
    { ".ME",  &s_text,  FK_TEXT },    { ".1ST", &s_text,  FK_TEXT },
    { ".NFO", &s_text,  FK_TEXT },    { ".DIZ", &s_text,  FK_TEXT },
    { ".ASC", &s_text,  FK_TEXT },    { ".MD",  &s_text,  FK_TEXT },
    { ".LOG", &s_text,  FK_TEXT },    { ".INI", &s_text,  FK_TEXT },
    { ".CFG", &s_text,  FK_TEXT },    { ".C",   &s_text,  FK_TEXT },
    { ".H",   &s_text,  FK_TEXT },    { ".CPP", &s_text,  FK_TEXT },
    { ".HPP", &s_text,  FK_TEXT },    { ".ASM", &s_text,  FK_TEXT },
    { ".INC", &s_text,  FK_TEXT },    { NULL,   NULL,     FK_OTHER }
};

/* the extension of the last component of 'path', dot included, or NULL */
const char *name_ext( const char *path )
{
    const char *at, *dot = NULL;

    if ( path == NULL ) {
        return NULL;
    }
    for ( at = path; *at; at++ ) {
        if ( *at == '\\' || *at == '/' || *at == ':' ) {
            dot = NULL;
        } else if ( *at == '.' ) {
            dot = at;
        }
    }
    return dot;
}

/* FK_* for 'name', and its icon in *icon when that is not NULL */
static int kind_of( const char *name, int *icon )
{
    const char *ext = name_ext( name );
    char up[8];
    int at, len;

    if ( icon != NULL ) {
        *icon = s_file;
    }
    if ( name == NULL ) {
        return FK_OTHER;
    }
    if ( ext == NULL ) {
        return FK_TEXT;
    }
    for ( len = 0; len < 7 && ext[len]; len++ ) {
        up[len] = (char)toupper( (unsigned char)ext[len] );
    }
    up[len] = 0;
    for ( at = 0; kinds[at].ext != NULL; at++ ) {
        if ( !strcmp( up, kinds[at].ext ) ) {
            if ( icon != NULL ) {
                *icon = *kinds[at].icon;
            }
            return kinds[at].kind;
        }
    }
    if ( len >= 2 && up[len - 1] == '_' ) {     /* COMPRESS.EXE's: SETUP.EX_ */
        if ( icon != NULL ) {
            *icon = s_mslz;
        }
        return FK_ARCHIVE;
    }
    return FK_OTHER;
}

int icon_for_name( const char *name )
{
    int icon;

    (void)kind_of( name, &icon );
    return icon;
}

int name_is_archive( const char *name )
{
    return kind_of( name, NULL ) == FK_ARCHIVE;
}

int name_is_text( const char *name )
{
    return kind_of( name, NULL ) == FK_TEXT;
}
