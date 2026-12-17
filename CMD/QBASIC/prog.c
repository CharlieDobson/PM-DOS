/*
 * PROG.C - a program's text: the module and its procedures, loaded from
 * a file and saved back to one.
 *
 * QBASIC SHOWS EACH PROCEDURE ON ITS OWN, so a file is cut up as it is
 * read, as QBasic 1.1 cuts it: SUB or FUNCTION to its END is a
 * procedure's text, with the remarks just above the SUB line (the blank
 * lines above those go); what comes after an END SUB and is not the next
 * procedure's goes to the module's end.  A procedure is given DEFtype
 * statements at its top for what its names are (DEFINT A-Z, say), as
 * QBasic shows it, so that each text says that by itself.
 *
 * SAVING puts the module first and then the procedures in the order of
 * their names, each after a blank line, and the file ends with one.  A
 * procedure's DEFtype lines, and a $STATIC or $DYNAMIC above it, are
 * written only where the file does not say the same already: QBasic 1.1
 * writes its own samples back byte for byte that way.  A DECLARE goes
 * at the top of the module for every FUNCTION that has none, and for a
 * SUB that the module or another procedure calls (with CALL or
 * without), in the order QBasic met them reading the file.
 */
#include "qb.h"

PROGTEXT ptext;

/* The editor's load indicator: told the percent done while a program is
   read (the first half) and put in form (LIST.C, the second half).
   NULL where nobody shows it (QBHOST). */
void (*load_percent)( int percent );

/* "done" of "total" as a part of "span" (at most 100), without overflow */
int load_share( uint32_t done, uint32_t total, int span )
{
    if ( total == 0 || done >= total ) {
        return span;
    }
    if ( total <= 0x01000000UL ) {
        return (int)(done * (uint32_t)span / total);
    }
    return (int)(done / (total / (uint32_t)span));
}

static void free_texts( void )
{
    int i;

    for ( i = 0; i < ptext.ntexts; i++ ) {
        doc_free( ptext.texts[i] );
        ptext.texts[i] = NULL;
    }
    ptext.ntexts = 0;
}

void prog_clear( void )
{
    /* the empty text first: without one the old program stays */
    DOC *fresh = doc_new();

    if ( fresh == NULL ) {
        out_of_memory();
        return;
    }
    free_texts();
    ptext.texts[0] = fresh;
    ptext.ntexts = 1;
    ptext.path[0] = 0;
    str_cpy( ptext.name, "Untitled" );
    ptext.modified = 0;
}

/* the program's file: its path, and its name as the title and the SUBs
   list show it (after the last \ or, with none, after the drive's
   colon - QBasic 1.1 shows "QBASIC A:NEW" as NEW.BAS) */
void prog_set_path( const char *path )
{
    const char *slash = str_rchr( path, '\\' );

    if ( slash == NULL ) {
        slash = str_rchr( path, ':' );
    }
    str_cpyn( ptext.path, path, sizeof( ptext.path ) );
    str_cpyn( ptext.name, slash ? slash + 1 : path, sizeof( ptext.name ) );
}

/* "ext" (".BAS") put after a file name that has no extension -> 0 if
   the path, "max" bytes with its end, has no room for it */
int path_default_ext( char *path, unsigned int max, const char *ext )
{
    const char *last = str_rchr( path, '\\' );

    if ( str_chr( last ? last : path, '.' ) != NULL ) {
        return 1;
    }
    return str_catn( path, ext, max );
}

/* ------------------------------------------------------------------ */
/* reading a line's shape                                              */
/* ------------------------------------------------------------------ */

static TOKEN line_toks[256];

/* the first statement's tokens, after a label or line number */
static TOKEN *first_tokens( const char *text, unsigned int len, int *count )
{
    int col;
    const char *msg;
    int n = lex_line( text, len, line_toks, 256, &col, &msg );

    if ( n < 1 ) {
        *count = 0;
        return NULL;
    }
    *count = n;
    n = 0;
    if ( line_toks[0].kind == TK_LINENUM ) {
        n++;
    }
    if ( line_toks[n].kind == TK_LABEL ) {
        n++;
    }
    *count -= n;
    return line_toks + n;
}

/* SUB or FUNCTION starting a procedure: its name and kind */
int prog_line_proc( const char *text, unsigned int len, char *name, int *kind )
{
    int count, i;
    TOKEN *tok = first_tokens( text, len, &count );

    if ( tok == NULL || count < 2 || tok[0].kind != TK_KW
      || (tok[0].kw != KW_SUB && tok[0].kw != KW_FUNCTION) || tok[1].kind != TK_ID ) {
        return 0;
    }
    *kind = tok[0].kw == KW_SUB ? PK_SUB : PK_FUNC;
    for ( i = 0; i < tok[1].len && i < NAME_MAX + 1; i++ ) {
        name[i] = text[tok[1].col + i];
    }
    name[i] = 0;
    return 1;
}

/* END SUB or END FUNCTION */
static int is_proc_end( const char *text, unsigned int len )
{
    int count;
    TOKEN *tok = first_tokens( text, len, &count );

    return tok != NULL && count >= 2 && tok[0].kind == TK_KW && tok[0].kw == KW_END
        && tok[1].kind == TK_KW && (tok[1].kw == KW_SUB || tok[1].kw == KW_FUNCTION);
}

/* a remark, a blank line or a DEFtype statement: what goes with the
   procedure below it.  -> 2 for a DEFtype statement, 1 for the others */
static int is_lead_line( const char *text, unsigned int len, uint8_t *deftype )
{
    int count, i, from, to, type;
    TOKEN *tok = first_tokens( text, len, &count );

    if ( tok == NULL || tok[0].kind == TK_EOL || tok[0].kind == TK_REM ) {
        return tok != NULL && (line_toks[0].kind != TK_LINENUM && line_toks[0].kind != TK_LABEL);
    }
    if ( tok[0].kind != TK_KW ) {
        return 0;
    }
    switch ( tok[0].kw ) {
    case KW_DEFINT: type = TY_INT; break;
    case KW_DEFLNG: type = TY_LONG; break;
    case KW_DEFSNG: type = TY_SINGLE; break;
    case KW_DEFDBL: type = TY_DOUBLE; break;
    case KW_DEFSTR: type = TY_STR; break;
    default:
        return 0;
    }
    /* follow it, to know what the procedures after it inherit */
    for ( i = 1; i < count && tok[i].kind == TK_ID; ) {
        from = ch_upper( text[tok[i].col] ) - 'A';
        to = from;
        i++;
        if ( i + 1 < count && tok[i].kind == TK_MINUS && tok[i + 1].kind == TK_ID ) {
            to = ch_upper( text[tok[i + 1].col] ) - 'A';
            i += 2;
        }
        if ( from >= 0 && to <= 25 && from <= to ) {
            for ( ; from <= to; from++ ) {
                deftype[from] = (uint8_t)type;
            }
        }
        if ( i < count && tok[i].kind == TK_COMMA ) {
            i++;
        } else {
            break;
        }
    }
    return 2;
}

/* the DEFtype statement giving "type" to every letter "deftype" gives it
   ("DEFINT A-Z", "DEFLNG I-N, X") -> its length, 0 if no letter has it */
static int defline( char *line, int type, const uint8_t *deftype )
{
    static const char *const kws[] = { "", "DEFINT", "DEFLNG", "DEFSNG", "DEFDBL", "DEFSTR" };
    int letter, start, len = 0;

    for ( letter = 0; letter < 26; ) {
        if ( deftype[letter] != type ) {
            letter++;
            continue;
        }
        start = letter;
        while ( letter < 26 && deftype[letter] == type ) {
            letter++;
        }
        if ( len == 0 ) {
            str_cpy( line, kws[type] );
            len = (int)str_len( line );
            line[len++] = ' ';
        } else {
            line[len++] = ',';
            line[len++] = ' ';
        }
        line[len++] = (char)('A' + start);
        if ( letter - 1 > start ) {
            line[len++] = '-';
            line[len++] = (char)('A' + letter - 1);
        }
    }
    line[len] = 0;
    return len;
}

/* DEFINT A-Z and the like: the statements that make "deftype" from all
   SINGLE, a type at a time */
static int add_deflines( DOC *doc, unsigned int at, const uint8_t *deftype )
{
    char line[128];
    int type, added = 0, len;

    for ( type = TY_INT; type <= TY_STR; type++ ) {
        if ( type == TY_SINGLE ) {
            continue;
        }
        len = defline( line, type, deftype );
        if ( len ) {
            if ( !doc_insert_line( doc, at + (unsigned int)added, line, (unsigned int)len ) ) {
                return -1;
            }
            added++;
        }
    }
    return added;
}

/* what a loaded line is, for where it goes */
enum { LK_OTHER, LK_BLANK, LK_REM, LK_DEF };

static int line_kind( const char *text, unsigned int len )
{
    int count;
    TOKEN *tok = first_tokens( text, len, &count );

    if ( tok == NULL || line_toks[0].kind == TK_LINENUM || line_toks[0].kind == TK_LABEL ) {
        return LK_OTHER;
    }
    if ( tok[0].kind == TK_EOL ) {
        return LK_BLANK;
    }
    if ( tok[0].kind == TK_REM ) {
        return LK_REM;
    }
    if ( tok[0].kind == TK_KW && (tok[0].kw == KW_DEFINT || tok[0].kw == KW_DEFLNG || tok[0].kw == KW_DEFSNG
                                  || tok[0].kw == KW_DEFDBL || tok[0].kw == KW_DEFSTR) ) {
        return LK_DEF;
    }
    return LK_OTHER;
}

/* a remark that is the $STATIC or $DYNAMIC metacommand: 1 or 2, else 0 */
static int meta_of( const char *text, unsigned int len )
{
    int count;
    unsigned int pos;
    TOKEN *tok = first_tokens( text, len, &count );

    if ( tok == NULL || tok[0].kind != TK_REM || line_toks[0].kind == TK_LINENUM || line_toks[0].kind == TK_LABEL ) {
        return 0;
    }
    pos = tok[0].col + ((tok[0].flags & TF_APOS) ? 1 : 3);
    while ( pos < len && (text[pos] == ' ' || text[pos] == '\t') ) {
        pos++;
    }
    if ( len - pos >= 7 && str_nicmp( text + pos, "$STATIC", 7 ) == 0 ) {
        return 1;
    }
    if ( len - pos >= 8 && str_nicmp( text + pos, "$DYNAMIC", 8 ) == 0 ) {
        return 2;
    }
    return 0;
}

static int defs_differ( const uint8_t *deftype )
{
    int i;

    for ( i = 0; i < 26; i++ ) {
        if ( deftype[i] != TY_SINGLE ) {
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* loading                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    char        **text;
    unsigned int *len;
    unsigned int  count, cap;
} PENDING;

static int pending_add( PENDING *p, const char *text, unsigned int len )
{
    if ( p->count == p->cap ) {
        unsigned int cap = p->cap ? p->cap * 2 : 16;
        char **gt = (char **)try_realloc( p->text, cap * sizeof( char * ) );
        unsigned int *gl;
        if ( gt == NULL ) {
            return 0;
        }
        p->text = gt;
        gl = (unsigned int *)try_realloc( p->len, cap * sizeof( unsigned int ) );
        if ( gl == NULL ) {
            return 0;
        }
        p->len = gl;
        p->cap = cap;
    }
    p->text[p->count] = (char *)try_alloc( len + 1 );
    if ( p->text[p->count] == NULL ) {
        return 0;
    }
    mem_cpy( p->text[p->count], text, len );
    p->len[p->count] = len;
    p->count++;
    return 1;
}

static int pending_flush( PENDING *p, DOC *doc )
{
    unsigned int i;
    int ok = 1;

    for ( i = 0; i < p->count; i++ ) {
        if ( ok && !doc_append( doc, p->text[i], p->len[i] ) ) {
            ok = 0;
        }
        xfree( p->text[i] );
    }
    p->count = 0;
    return ok;
}

/* a document's first, empty line goes once something is added */
static void drop_first_empty( DOC *doc )
{
    if ( doc->count > 1 && doc->lines[0].len == 0 && doc->lines[0].text == NULL ) {
        doc_delete_lines( doc, 0, 1 );
    }
}

static void pending_drop( PENDING *p )
{
    unsigned int i;

    for ( i = 0; i < p->count; i++ ) {
        xfree( p->text[i] );
    }
    p->count = 0;
}

static DOC *new_proc_text( const char *name, int kind );

/* A SUB or FUNCTION line read.  As QBasic: the remarks just above it
   (no blank line between) go into the procedure's text, and the blank
   lines above them go; a DEFtype statement right above the SUB line is
   the procedure's (the DEFtype lines its text starts with say what it
   made), one higher up among the remarks stays the module's.  The rest
   of what was waiting goes to the module's end.  The text starts with
   DEFtype lines for what its names are, as QBasic shows it. */
static int start_proc( PENDING *pend, const char *line, unsigned int len, const char *name, int kind,
                       const uint8_t *deftype, DOC **cur )
{
    unsigned int n = pend->count, k = n, j, i, last_rem = n;
    int ok = 1, lk;
    DOC *doc;

    while ( k > 0 && ((lk = line_kind( pend->text[k - 1], pend->len[k - 1] )) == LK_REM || lk == LK_DEF) ) {
        k--;
    }
    for ( j = k; j > 0 && line_kind( pend->text[j - 1], pend->len[j - 1] ) == LK_BLANK; j-- ) {
    }
    for ( i = k; i < n; i++ ) {
        if ( line_kind( pend->text[i], pend->len[i] ) == LK_REM ) {
            last_rem = i;
        }
    }
    for ( i = 0; i < n && ok; i++ ) {
        if ( i < j || (last_rem < n && i >= k && i < last_rem && line_kind( pend->text[i], pend->len[i] ) == LK_DEF) ) {
            ok = doc_append( ptext.texts[0], pend->text[i], pend->len[i] );
        }
    }
    doc = ok ? new_proc_text( name, kind ) : NULL;
    if ( doc == NULL || (defs_differ( deftype ) && add_deflines( doc, 1, deftype ) < 0) ) {
        ok = 0;
    }
    for ( i = k; i < n && ok; i++ ) {
        if ( line_kind( pend->text[i], pend->len[i] ) == LK_REM ) {
            ok = doc_append( doc, pend->text[i], pend->len[i] );
        }
    }
    if ( ok ) {
        ok = doc_append( doc, line, len );
        drop_first_empty( doc );
    }
    pending_drop( pend );
    *cur = doc;
    return ok;
}

static DOC *new_proc_text( const char *name, int kind )
{
    DOC *doc;

    if ( ptext.ntexts > MAX_PROCS ) {
        return NULL;
    }
    doc = doc_new();
    if ( doc == NULL ) {
        return NULL;
    }
    str_cpyn( doc->pname, name, sizeof( doc->pname ) );
    doc->pkind = (uint8_t)kind;
    ptext.texts[ptext.ntexts++] = doc;
    return doc;
}

int prog_load( const char *path )
{
    uint32_t handle, size, read_bytes = 0;
    unsigned int got, pos, len = 0;
    uint8_t *buf;
    char *line;
    int rc, last_cr = 0, ok = 1, state = 0, kind, at_eof = 0;
    char name[NAME_MAX + 2];
    uint8_t deftype[26];
    DOC *cur = NULL;
    PENDING pend;

    rc = sys_open_read( path, &handle );
    if ( rc != 0 ) {
        return rc;
    }
    buf = (uint8_t *)try_alloc( 8192 );
    line = (char *)try_alloc( MAX_LINE + 1 );
    if ( buf == NULL || line == NULL ) {
        xfree( buf );
        xfree( line );
        sys_close( handle );
        return -1;
    }
    prog_clear();
    mem_set( deftype, TY_SINGLE, sizeof( deftype ) );
    mem_set( &pend, 0, sizeof( pend ) );
    if ( sys_file_size( handle, &size ) != 0 ) {
        size = 0;
    }
    /* state: 0 the module, 1 inside a procedure, 2 after one */
    for ( ;; ) {
        rc = sys_read( handle, buf, 8192, &got );
        if ( rc != 0 || got == 0 ) {
            break;
        }
        read_bytes += got;
        for ( pos = 0; pos <= got && ok; pos++ ) {
            int ch = pos < got ? buf[pos] : -1, end_line = 0;
            if ( ch == 26 ) {
                at_eof = 1;
                break;
            }
            if ( ch < 0 ) {
                break;
            }
            if ( ch == '\n' ) {
                if ( last_cr ) {
                    last_cr = 0;
                    continue;
                }
                end_line = 1;
            } else if ( ch == '\r' ) {
                end_line = 1;
                last_cr = 1;
            } else {
                last_cr = 0;
                if ( len < MAX_LINE ) {
                    line[len++] = (char)ch;
                }
                continue;
            }
            if ( !end_line ) {
                continue;
            }
            /* a whole line: where does it go? */
            if ( state == 1 ) {
                ok = doc_append( cur, line, len );
                if ( is_proc_end( line, len ) ) {
                    state = 2;
                }
            } else if ( prog_line_proc( line, len, name, &kind ) ) {
                ok = start_proc( &pend, line, len, name, kind, deftype, &cur );
                state = 1;
            } else if ( is_lead_line( line, len, deftype ) ) {
                ok = pending_add( &pend, line, len );
            } else {
                ok = pending_flush( &pend, ptext.texts[0] ) && doc_append( ptext.texts[0], line, len );
                state = state == 2 ? 2 : 0;
            }
            len = 0;
        }
        if ( load_percent != NULL ) {
            load_percent( load_share( read_bytes, size, 50 ) );     /* the reading: the first half */
        }
        if ( at_eof || !ok ) {
            break;
        }
    }
    if ( ok && len > 0 ) {
        /* the last line, with no line end after it */
        if ( state == 1 ) {
            ok = doc_append( cur, line, len );
        } else {
            ok = pending_add( &pend, line, len );
        }
    }
    if ( ok ) {
        ok = pending_flush( &pend, ptext.texts[0] );
    } else {
        pending_flush( &pend, ptext.texts[0] );
    }
    xfree( pend.text );
    xfree( pend.len );
    xfree( buf );
    xfree( line );
    sys_close( handle );
    drop_first_empty( ptext.texts[0] );
    if ( !ok || rc != 0 ) {
        prog_clear();
        return ok ? rc : -1;
    }
    prog_set_path( path );
    ptext.modified = 0;
    return 0;
}

/* ------------------------------------------------------------------ */
/* procedures                                                          */
/* ------------------------------------------------------------------ */

int prog_find( const char *name )
{
    int i;
    unsigned int len = str_len( name );

    for ( i = 1; i < ptext.ntexts; i++ ) {
        const char *have = ptext.texts[i]->pname;
        unsigned int hlen = str_len( have );
        /* the name may carry its suffix on either side */
        if ( hlen > 0 && lex_suffix_type( have[hlen - 1] ) != TY_NONE ) {
            hlen--;
        }
        if ( len > 0 && lex_suffix_type( name[len - 1] ) != TY_NONE && str_nicmp( have, name, hlen ) == 0
          && hlen == len - 1 ) {
            return i;
        }
        if ( hlen == len && str_nicmp( have, name, len ) == 0 ) {
            return i;
        }
    }
    return -1;
}

/* the module's DEFtype letters at its end, which a new procedure gets */
static void module_deftypes( uint8_t *deftype )
{
    DOC *doc = ptext.texts[0];
    unsigned int i;

    mem_set( deftype, TY_SINGLE, 26 );
    for ( i = 0; i < doc->count; i++ ) {
        is_lead_line( doc->lines[i].text ? doc->lines[i].text : "", doc->lines[i].len, deftype );
    }
}

/* a new procedure, "SUB name" and "END SUB" -> its text, -1; *heading
   is the heading's line (after any DEFtype lines) */
int prog_add_proc( const char *name, int kind, unsigned int *heading )
{
    DOC *doc;
    char line[NAME_MAX + 16];
    uint8_t deftype[26];
    int added;

    if ( prog_find( name ) >= 0 ) {
        return -1;
    }
    doc = new_proc_text( name, kind );
    if ( doc == NULL ) {
        return -1;
    }
    module_deftypes( deftype );
    added = defs_differ( deftype ) ? add_deflines( doc, 0, deftype ) : 0;
    str_cpy( line, kind == PK_SUB ? "SUB " : "FUNCTION " );
    str_catn( line, name, sizeof( line ) );
    if ( added < 0 || !doc_set_line( doc, (unsigned int)added, line, str_len( line ) )
      || !doc_append( doc, kind == PK_SUB ? "END SUB" : "END FUNCTION", kind == PK_SUB ? 7 : 12 ) ) {
        prog_delete_proc( ptext.ntexts - 1 );
        return -1;
    }
    ptext.modified = 1;
    *heading = (unsigned int)added;
    return ptext.ntexts - 1;
}

void prog_delete_proc( int text )
{
    int i;

    if ( text < 1 || text >= ptext.ntexts ) {
        return;
    }
    doc_free( ptext.texts[text] );
    for ( i = text; i < ptext.ntexts - 1; i++ ) {
        ptext.texts[i] = ptext.texts[i + 1];
    }
    ptext.ntexts--;
    ptext.texts[ptext.ntexts] = NULL;
    ptext.modified = 1;
}

/* ------------------------------------------------------------------ */
/* saving                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t     handle;
    uint8_t      buf[4096];
    unsigned int used;
    int          rc;
} WRITER;

static void w_bytes( WRITER *w, const char *text, unsigned int len )
{
    unsigned int done;

    while ( len > 0 && w->rc == 0 ) {
        unsigned int n = sizeof( w->buf ) - w->used;
        if ( n > len ) {
            n = len;
        }
        mem_cpy( w->buf + w->used, text, n );
        w->used += n;
        text += n;
        len -= n;
        if ( w->used == sizeof( w->buf ) ) {
            w->rc = sys_write( w->handle, w->buf, w->used, &done );
            w->used = 0;
        }
    }
}

static void w_line( WRITER *w, const char *text, unsigned int len )
{
    w_bytes( w, text, len );
    w_bytes( w, "\r\n", 2 );
}

/* a name's letters, upper case and without its suffix */
static void name_key( const char *text, unsigned int len, char *key )
{
    unsigned int n;

    if ( len > 0 && lex_suffix_type( text[len - 1] ) != TY_NONE ) {
        len--;
    }
    for ( n = 0; n < len && n < NAME_MAX; n++ ) {
        key[n] = (char)ch_upper( text[n] );
    }
    key[n] = 0;
}

/* The procedures (texts 1 on) the module already DECLAREs: declared[t]
   set for each, by one pass over the module.  keys[t] is text t's name
   as name_key makes it. */
static void find_declares( char (*keys)[NAME_MAX + 2], uint8_t *declared )
{
    DOC *doc = ptext.texts[0];
    unsigned int i;
    int count, t, left = ptext.ntexts - 1;
    TOKEN *tok;
    char have[NAME_MAX + 2];

    for ( i = 0; i < doc->count && left > 0; i++ ) {
        LINE *ln = &doc->lines[i];
        tok = first_tokens( ln->text ? ln->text : "", ln->len, &count );
        if ( tok == NULL || count < 3 || tok[0].kind != TK_KW || tok[0].kw != KW_DECLARE
          || tok[1].kind != TK_KW || (tok[1].kw != KW_SUB && tok[1].kw != KW_FUNCTION)
          || tok[2].kind != TK_ID ) {
            continue;
        }
        name_key( ln->text + tok[2].col, tok[2].len, have );
        for ( t = 1; t < ptext.ntexts; t++ ) {
            if ( !declared[t] && tok[1].kw == (ptext.texts[t]->pkind == PK_SUB ? KW_SUB : KW_FUNCTION)
              && str_cmp( have, keys[t] ) == 0 ) {
                declared[t] = 1;
                left--;
            }
        }
    }
}

/* Is a SUB called anywhere in the program but in itself - CALL name, or
   the name starting a statement?  (QBasic writes a DECLARE for such a
   SUB, and for every FUNCTION; a SUB nothing else calls gets none.)
   One pass over the program for every SUB: called[t] set, and met[t]
   where its first call is, a PLACE( line, token ) with the lines counted
   through the module and then the procedures, the order the file was
   read in */
#define PLACE( line, token )    (((uint32_t)(line) << 8) + (uint32_t)(token))   /* 256 tokens a line */

static void find_first_calls( char (*keys)[NAME_MAX + 2], uint8_t *called, uint32_t *met )
{
    TOKEN *toks = line_toks;
    char have[NAME_MAX + 2];
    int t, u, count, i, start, col, is_call, left = 0;
    unsigned int line;
    uint32_t lines = 0;
    const char *msg;
    LINE *ln;

    for ( u = 1; u < ptext.ntexts; u++ ) {
        if ( ptext.texts[u]->pkind == PK_SUB ) {
            left++;
        }
    }
    for ( t = 0; t < ptext.ntexts && left > 0; t++ ) {
        for ( line = 0; line < ptext.texts[t]->count && left > 0; line++ ) {
            ln = &ptext.texts[t]->lines[line];
            count = lex_line( ln->text ? ln->text : "", ln->len, toks, 256, &col, &msg );
            for ( i = 0, start = 1; i < count; i++ ) {
                if ( toks[i].kind == TK_LINENUM || toks[i].kind == TK_LABEL ) {
                    continue;
                }
                /* the tokens end with TK_EOL, so toks[i + 1] is there */
                is_call = start && toks[i].kind == TK_KW && toks[i].kw == KW_CALL;
                if ( is_call ) {
                    i++;
                }
                if ( (start || is_call) && toks[i].kind == TK_ID ) {
                    name_key( ln->text + toks[i].col, toks[i].len, have );
                    for ( u = 1; u < ptext.ntexts; u++ ) {
                        /* a SUB's own text does not count */
                        if ( u != t && !called[u] && ptext.texts[u]->pkind == PK_SUB && str_cmp( have, keys[u] ) == 0 ) {
                            called[u] = 1;
                            met[u] = PLACE( lines + line, i );
                            left--;
                        }
                    }
                }
                start = toks[i].kind == TK_COLON
                        || (toks[i].kind == TK_KW && (toks[i].kw == KW_THEN || toks[i].kw == KW_ELSE));
            }
        }
        lines += ptext.texts[t]->count;
    }
}

/* the suffix a name of type "type" is written with */
static char type_suffix( int type )
{
    switch ( type ) {
    case TY_INT:    return '%';
    case TY_LONG:   return '&';
    case TY_DOUBLE: return '#';
    case TY_STR:    return '$';
    }
    return '!';
}

/* the procedure's text up to its SUB or FUNCTION line: the types its
   DEFtype lines give, from all SINGLE -> the heading's line, or count */
static unsigned int proc_heading( DOC *doc, uint8_t *deftype )
{
    unsigned int i;
    char name[NAME_MAX + 2];
    int kind;
    LINE *ln;

    mem_set( deftype, TY_SINGLE, 26 );
    for ( i = 0; i < doc->count; i++ ) {
        ln = &doc->lines[i];
        if ( prog_line_proc( ln->text ? ln->text : "", ln->len, name, &kind ) ) {
            return i;
        }
        is_lead_line( ln->text ? ln->text : "", ln->len, deftype );
    }
    return doc->count;
}

static void out_add( char *out, unsigned int max, const char *text, unsigned int len )
{
    unsigned int at = str_len( out );

    while ( len-- > 0 && at + 1 < max ) {
        out[at++] = *text++;
    }
    out[at] = 0;
}

static void out_add_type( char *out, unsigned int max, const char *name, unsigned int len, const uint8_t *deftype )
{
    char sfx[2];
    int letter = ch_upper( name[0] ) - 'A';

    sfx[0] = type_suffix( letter >= 0 && letter < 26 ? deftype[letter] : TY_SINGLE );
    sfx[1] = 0;
    out_add( out, max, name, len );
    out_add( out, max, sfx, 1 );
}

/* DECLARE SUB name (its parameters), as QBasic writes one: each name
   with the suffix of its type unless AS gives the type, a FUNCTION's
   name too ("DECLARE FUNCTION Bar! (a%, b AS STRING)") -> 0 if none */
static int declare_for( DOC *doc, char *out, unsigned int max )
{
    uint8_t deftype[26];
    unsigned int at = proc_heading( doc, deftype );
    LINE *ln;
    int count, i, depth;
    TOKEN *tok;
    const char *text;

    if ( at >= doc->count ) {
        return 0;
    }
    ln = &doc->lines[at];
    text = ln->text ? ln->text : "";
    tok = first_tokens( text, ln->len, &count );
    if ( tok == NULL || count < 2 || tok[1].kind != TK_ID ) {
        return 0;
    }
    str_cpyn( out, tok[0].kw == KW_SUB ? "DECLARE SUB " : "DECLARE FUNCTION ", max );
    if ( tok[0].kw == KW_FUNCTION && tok[1].kw == 0 ) {
        out_add_type( out, max, text + tok[1].col, tok[1].len, deftype );
    } else {
        out_add( out, max, text + tok[1].col, tok[1].len );
    }
    out_add( out, max, " (", 2 );
    i = 2;
    if ( tok[i].kind == TK_LPAREN ) {
        for ( i++; tok[i].kind == TK_ID; ) {
            /* a parameter: name, (), AS type */
            int has_as = 0, j;
            for ( j = i + 1, depth = 0; tok[j].kind != TK_EOL; j++ ) {
                if ( tok[j].kind == TK_LPAREN ) {
                    depth++;
                } else if ( tok[j].kind == TK_RPAREN && --depth < 0 ) {
                    break;
                } else if ( depth == 0 && tok[j].kind == TK_COMMA ) {
                    break;
                } else if ( depth == 0 && tok[j].kind == TK_KW && tok[j].kw == KW_AS ) {
                    has_as = 1;
                }
            }
            if ( tok[i].kw == 0 && !has_as ) {
                out_add_type( out, max, text + tok[i].col, tok[i].len, deftype );
            } else {
                out_add( out, max, text + tok[i].col, tok[i].len );
            }
            for ( i++; i < j; i++ ) {
                if ( tok[i].kind == TK_LPAREN || tok[i].kind == TK_RPAREN ) {
                    out_add( out, max, tok[i].kind == TK_LPAREN ? "(" : ")", 1 );
                } else {
                    out_add( out, max, " ", 1 );
                    if ( tok[i].kind == TK_KW ) {
                        out_add( out, max, kw_name( tok[i].kw ), str_len( kw_name( tok[i].kw ) ) );
                    } else {
                        out_add( out, max, text + tok[i].col, tok[i].len );
                    }
                }
            }
            if ( tok[i].kind != TK_COMMA ) {
                break;
            }
            out_add( out, max, ", ", 2 );
            i++;
        }
    }
    out_add( out, max, ")", 1 );
    return str_len( out ) + 1 < max;
}

/* the DEFtype lines that turn the types "from" into "to": a line for each
   type some letter must change to, naming every letter of that type */
static void w_deflines( WRITER *w, const uint8_t *from, const uint8_t *to )
{
    char line[128];
    int type, letter, len;

    for ( type = TY_INT; type <= TY_STR; type++ ) {
        for ( letter = 0; letter < 26; letter++ ) {
            if ( to[letter] == type && from[letter] != type ) {
                break;
            }
        }
        if ( letter < 26 ) {
            len = defline( line, type, to );
            w_line( w, line, (unsigned int)len );
        }
    }
}

/* a line written: the state a reader of the file has after it */
typedef struct {
    uint8_t deftype[26];        /* DEFtype's letters */
    int     meta;               /* 1 $STATIC (QBasic's default), 2 $DYNAMIC */
    int     blank;              /* the last line written was blank (or none was) */
} WSTATE;

static void w_text_line( WRITER *w, WSTATE *ws, LINE *ln )
{
    const char *text = ln->text ? ln->text : "";
    int meta = meta_of( text, ln->len );

    w_line( w, text, ln->len );
    if ( meta ) {
        ws->meta = meta;
    }
    ws->blank = line_kind( text, ln->len ) == LK_BLANK;
}

/* A procedure, as QBasic writes one: a blank line before it; DEFtype
   lines only if what it needs is not what the file says already (QBasic
   shows them at the top of each procedure, but writes them only then);
   the same for a $STATIC or $DYNAMIC above it */
static void w_proc( WRITER *w, WSTATE *ws, DOC *doc )
{
    uint8_t need[26];
    unsigned int at = proc_heading( doc, need ), i;
    LINE *ln;
    int meta;

    if ( !ws->blank ) {
        w_line( w, "", 0 );
    }
    if ( mem_cmp( need, ws->deftype, 26 ) != 0 ) {
        w_deflines( w, ws->deftype, need );
        mem_cpy( ws->deftype, need, 26 );
    }
    for ( i = 0; i < doc->count; i++ ) {
        ln = &doc->lines[i];
        if ( i < at ) {
            if ( line_kind( ln->text ? ln->text : "", ln->len ) == LK_DEF ) {
                continue;
            }
            meta = meta_of( ln->text ? ln->text : "", ln->len );
            if ( meta ) {
                if ( meta != ws->meta ) {
                    w_line( w, meta == 1 ? "REM $STATIC" : "REM $DYNAMIC", meta == 1 ? 11 : 12 );
                    ws->meta = meta;
                    ws->blank = 0;
                }
                continue;
            }
        }
        w_text_line( w, ws, ln );
    }
}

int prog_save( const char *path )
{
    WRITER *w;
    DOC *doc;
    unsigned int i, done;
    int t, order[MAX_PROCS + 1], n, j, k, added = 0;
    uint32_t *met, lines, at;
    char (*keys)[NAME_MAX + 2];
    uint8_t *called, *declared;
    static char decl[MAX_LINE + 1];
    WSTATE ws;

    /* The DECLAREs the module lacks go at its top first, as QBasic's do:
       for every FUNCTION, and for a SUB that is called from the module
       or from another procedure (CALL or not).  QBasic writes
       them in the order it met the procedures as it read the file: a SUB
       at its first call or at its own text, whichever comes first, a
       FUNCTION at its own text (a FUNCTION's name in an expression above
       it is no meeting). */
    met = (uint32_t *)try_alloc( (unsigned int)ptext.ntexts * (sizeof( uint32_t ) + 2 + NAME_MAX + 2) );
    if ( met == NULL ) {
        return ERR_NOMEM;
    }
    keys = (char (*)[NAME_MAX + 2])(met + ptext.ntexts);
    called = (uint8_t *)(keys + ptext.ntexts);
    declared = called + ptext.ntexts;
    mem_set( called, 0, (unsigned int)ptext.ntexts * 2 );
    for ( t = 1; t < ptext.ntexts; t++ ) {
        name_key( ptext.texts[t]->pname, str_len( ptext.texts[t]->pname ), keys[t] );
    }
    find_first_calls( keys, called, met );
    find_declares( keys, declared );
    n = 0;
    lines = ptext.texts[0]->count;
    for ( t = 1; t < ptext.ntexts; t++ ) {
        doc = ptext.texts[t];
        at = PLACE( lines, 0 );
        if ( called[t] && met[t] < at ) {
            at = met[t];                        /* (else called further down only) */
        }
        lines += doc->count;
        if ( declared[t] || (doc->pkind != PK_FUNC && !called[t]) ) {
            continue;
        }
        for ( j = n++; j > 0 && met[order[j - 1]] > at; j-- ) {
            order[j] = order[j - 1];
        }
        order[j] = t;
        met[t] = at;
    }
    xfree( met );
    for ( j = 0; j < n; j++ ) {
        if ( declare_for( ptext.texts[order[j]], decl, sizeof( decl ) ) ) {
            if ( !doc_insert_line( ptext.texts[0], (unsigned int)added, decl, str_len( decl ) ) ) {
                return ERR_NOMEM;
            }
            added++;
        }
    }
    w = (WRITER *)try_alloc( sizeof( WRITER ) );
    if ( w == NULL ) {
        return ERR_NOMEM;
    }
    w->used = 0;
    w->rc = sys_create( path, &w->handle );
    if ( w->rc != 0 ) {
        int rc = w->rc;
        xfree( w );
        return rc;
    }
    mem_set( ws.deftype, TY_SINGLE, sizeof( ws.deftype ) );
    ws.meta = 1;
    ws.blank = 1;
    doc = ptext.texts[0];
    for ( i = 0; i < doc->count; i++ ) {
        /* a module that is one empty line is nothing at all */
        if ( doc->count == 1 && doc->lines[0].len == 0 ) {
            break;
        }
        is_lead_line( doc->lines[i].text ? doc->lines[i].text : "", doc->lines[i].len, ws.deftype );
        w_text_line( w, &ws, &doc->lines[i] );
    }
    /* the procedures, by name */
    n = 0;
    for ( t = 1; t < ptext.ntexts; t++ ) {
        order[n++] = t;
    }
    for ( j = 1; j < n; j++ ) {
        k = order[j];
        for ( t = j - 1; t >= 0 && str_icmp( ptext.texts[order[t]]->pname, ptext.texts[k]->pname ) > 0; t-- ) {
            order[t + 1] = order[t];
        }
        order[t + 1] = k;
    }
    for ( j = 0; j < n; j++ ) {
        w_proc( w, &ws, ptext.texts[order[j]] );
    }
    if ( !ws.blank ) {
        w_line( w, "", 0 );                     /* QBasic ends a file with a blank line */
    }
    if ( w->used && w->rc == 0 ) {
        w->rc = sys_write( w->handle, w->buf, w->used, &done );
    }
    if ( sys_close( w->handle ) != 0 && w->rc == 0 ) {
        w->rc = ERR_ACCESS;
    }
    t = w->rc;
    xfree( w );
    if ( t == 0 ) {
        prog_set_path( path );
        ptext.modified = 0;
    }
    return t;
}
