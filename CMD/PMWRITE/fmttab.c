/*
 * FMTTAB.C - the formats there are, and which one a file is.
 *
 * Each format is one F_*.C file that defines one FORMAT; this is the
 * list of them, in the order of FMT.H's numbers, which is also the
 * order the Open and Save As dialogs show.
 */
#include "fmt.h"

extern const FORMAT fmt_txt, fmt_rtf, fmt_docx, fmt_odt, fmt_doc, fmt_winword, fmt_worddos,
                    fmt_write, fmt_wordstar, fmt_wordperfect, fmt_amipro, fmt_wordpro, fmt_pdf;

const FORMAT *const formats[FMT_COUNT] = {
    NULL,
    &fmt_txt, &fmt_rtf, &fmt_docx, &fmt_odt, &fmt_doc, &fmt_winword, &fmt_worddos,
    &fmt_write, &fmt_wordstar, &fmt_wordperfect, &fmt_amipro, &fmt_wordpro, &fmt_pdf
};

const FORMAT *fmt_get( int id )
{
    return id > FMT_NONE && id < FMT_COUNT ? formats[id] : NULL;
}

void fmt_ext_of( const char *name, char *ext )
{
    const char *dot = NULL;
    int len = 0;

    for ( ; *name; name++ ) {
        if ( *name == '.' ) {
            dot = name;
        } else if ( *name == '\\' || *name == '/' || *name == ':' ) {
            dot = NULL;
        }
    }
    if ( dot != NULL ) {
        for ( dot++; *dot && len < 7; dot++ ) {
            ext[len++] = (char)ch_upper( *dot );
        }
    }
    ext[len] = 0;
}

int fmt_detect( const uint8_t *data, uint32_t len, const char *name )
{
    char ext[8];
    int id, sure, best = FMT_NONE, best_sure = 0;

    fmt_ext_of( name, ext );
    for ( id = FMT_NONE + 1; id < FMT_COUNT; id++ ) {
        if ( formats[id]->detect == NULL ) {
            continue;
        }
        sure = formats[id]->detect( data, len, ext );
        if ( sure > best_sure ) {
            best_sure = sure;
            best = id;
        }
    }
    return best;
}
