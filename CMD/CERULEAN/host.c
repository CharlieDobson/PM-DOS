/*
 * HOST.C - CERHOST.EXE: Cerulean's engine as a Windows console program,
 * for checking it without booting PM-DOS.  Not shipped; MKHOST.CMD
 * builds it.
 *
 *   CERHOST dom page.htm                 the tree HTML.C makes, as text
 *   CERHOST css sheet.css [width height] what CSSPARSE.C makes of a sheet
 *   CERHOST decl name value              one declaration, as CSSPROP.C reads it
 *   CERHOST sel "a > b"                  one selector list, as it is understood
 *   CERHOST style page.htm sheet.css [width height [dump]]
 *                                        every element's style worked out
 *   CERHOST match page.htm sheet.css [width height]
 *                                        the sheet's rules for each element
 *   CERHOST text out.bmp [16|256 [family]]
 *                                        FONT.C's type, as a picture
 *   CERHOST render page.htm sheet.css width height out.bmp [16|256]
 *                                        the page laid out for a window of that size, and
 *                                        the whole of it drawn
 *   CERHOST boxes page.htm sheet.css width height
 *                                        the boxes and where they went, as text
 *   CERHOST form page.htm                every field filled until it takes no more, every
 *                                        form sent by each of its buttons, and the heap after
 *
 * "sheet.css" may be "-" for a page with no sheet but its own.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cbase.h"
#include <time.h>
#include "dom.h"
#include "css.h"
#include "style.h"
#include "font.h"
#include "box.h"
#include "disp.h"
#include "hgfx.h"
#include "url.h"
#include "charset.h"
#include "image.h"
#include "fetch.h"
#include "cache.h"
#include "page.h"
#include "net.h"
#include "forms.h"

void __stdcall Sleep( unsigned long ms );       /* Windows: the processor given up for a moment */

int css_tables_ok( void );
int style_tables_ok( void );
extern void (*css_dropped)( const char *text, unsigned int len );
const char *css_prop_name( int prop );
#include "sys.h"

int mem_reclaim( void )
{
    return 0;
}

void out_of_memory( void )
{
    fprintf( stderr, "CERHOST: out of memory\n" );
}

static char *read_file( const char *path, unsigned int *len )
{
    FILE *file = fopen( path, "rb" );
    long  size;
    char *data;

    if ( file == NULL ) {
        fprintf( stderr, "CERHOST: cannot open %s\n", path );
        exit( 1 );
    }
    fseek( file, 0, SEEK_END );
    size = ftell( file );
    fseek( file, 0, SEEK_SET );
    data = (char *)malloc( (size_t)size + 1 );
    if ( data == NULL || fread( data, 1, (size_t)size, file ) != (size_t)size ) {
        fprintf( stderr, "CERHOST: cannot read %s\n", path );
        exit( 1 );
    }
    data[size] = 0;
    fclose( file );
    *len = (unsigned int)size;
    return data;
}

static void dump_node( const NODE *node, int depth )
{
    const NODE  *child;
    unsigned int index;

    if ( node->type == NODE_TEXT ) {
        if ( node->flags & NF_BLANK ) {
            return;
        }
        printf( "%*s\"", depth * 2, "" );
        for ( index = 0; index < node->len && index < 60; index++ ) {
            char ch = node->text[index];

            putchar( ch == '\n' ? ' ' : ch );
        }
        printf( node->len > 60 ? "...\"\n" : "\"\n" );
        return;
    }
    if ( node->type == NODE_ELEMENT ) {
        printf( "%*s<%s", depth * 2, "", atom_text( node->tag ) );
        for ( index = 0; index < node->nattrs; index++ ) {
            printf( " %s=\"%.40s\"", atom_text( node->attrs[index].name ), node->attrs[index].value );
        }
        printf( ">\n" );
    }
    for ( child = node->first; child != NULL; child = child->next ) {
        dump_node( child, depth + (node->type == NODE_ELEMENT) );
    }
}

static int cmd_dom( const char *path )
{
    unsigned int len;
    char        *text = read_file( path, &len );
    ARENA       *arena = NULL;
    OOMTRAP      trap;
    DOC         *doc;

    if ( oom_enter( &trap ) ) {
        arena_free( arena );
        fprintf( stderr, "CERHOST: the page is too big\n" );
        return 1;
    }
    doc = html_parse( text, len, &arena );
    oom_leave( &trap );
    dump_node( doc->root, 0 );
    printf( "title: %s\nnodes: %u, arena %u bytes, heap %u\n", doc->title ? doc->title : "(none)",
            doc->nodes, arena_used( arena ), heap_in_use() );
    arena_free( arena );
    printf( "heap after: %u\n", heap_in_use() );
    free( text );
    return 0;
}

static void print_decl( const DECL *decl )
{
    static const char *const units[] = { "px", "em", "rem", "%", "vw", "vh", "vmin", "vmax", "ex", "ch" };
    const CALC    *calc;
    const char    *name;
    const CONTENT *item;

    printf( "  %s%s: ", css_prop_name( decl->prop ), decl->important ? " !" : "" );
    switch ( decl->type ) {
    case VT_KEYWORD:
        printf( "%s\n", keyword_text( decl->value.num ) );
        break;
    case VT_LENGTH:
        printf( "%.4f%s\n", decl->value.num / 65536.0, units[decl->unit] );
        break;
    case VT_NUMBER:
        printf( "%.4f\n", decl->value.num / 65536.0 );
        break;
    case VT_INTEGER:
        printf( "%ld\n", (long)decl->value.num );
        break;
    case VT_COLOR:
        printf( "#%08lX\n", (unsigned long)decl->value.color );
        break;
    case VT_STRING:
        printf( "\"%s\"\n", (const char *)decl->value.ptr );
        break;
    case VT_URL:
        printf( "url(%s)\n", (const char *)decl->value.ptr );
        break;
    case VT_CALC:
        calc = (const CALC *)decl->value.ptr;
        printf( "calc( %.3fpx + %.3f%% + %.3fem + %.3frem + %.3fvw + %.3fvh )\n", calc->px / 65536.0,
                calc->pct / 65536.0, calc->em / 65536.0, calc->rem / 65536.0, calc->vw / 65536.0,
                calc->vh / 65536.0 );
        break;
    case VT_FONTS:
        for ( name = (const char *)decl->value.ptr; *name != 0; name += strlen( name ) + 1 ) {
            printf( "[%s] ", name );
        }
        printf( "\n" );
        break;
    case VT_CONTENT:
        for ( item = (const CONTENT *)decl->value.ptr; item != NULL; item = item->next ) {
            if ( item->kind == CI_STRING ) {
                printf( "\"%s\" ", item->text );
            } else if ( item->kind == CI_ATTR ) {
                printf( "attr(%s) ", atom_text( item->attr ) );
            } else {
                printf( "%s ", item->kind == CI_OPEN_QUOTE ? "open-quote" : "close-quote" );
            }
        }
        printf( "\n" );
        break;
    case VT_CUSTOM:
        printf( "%s = %s\n", atom_text( ((const CUSTOM *)decl->value.ptr)->name ),
                ((const CUSTOM *)decl->value.ptr)->text );
        break;
    default:
        printf( "var: %s\n", ((const PENDING *)decl->value.ptr)->text );
        break;
    }
}

static int cmd_decl( const char *name, const char *value )
{
    ARENA       *arena = arena_new( 4096 );
    DECL         decls[32];
    unsigned int count, index;

    count = css_parse_decl( arena, name, strlen( name ), value, strlen( value ), 0, decls, 32 );
    printf( "%s: %s -> %u\n", name, value, count );
    for ( index = 0; index < count; index++ ) {
        print_decl( &decls[index] );
    }
    arena_free( arena );
    return 0;
}

static void print_selector( const SELECTOR *selector );

static void print_compound( const COMPOUND *compound )
{
    static const char *const joins[] = { "", " ", " > ", " + ", " ~ " };
    static const char *const ops[] = { "", "=", "~=", "|=", "^=", "$=", "*=" };
    const SIMPLE *test;

    if ( compound->left != NULL ) {
        print_compound( compound->left );
        printf( "%s", joins[compound->combinator] );
    }
    if ( compound->tests == NULL ) {
        printf( "*" );
    }
    for ( test = compound->tests; test != NULL; test = test->next ) {
        switch ( test->kind ) {
        case ST_TAG:   printf( "%s", atom_text( test->name ) ); break;
        case ST_ID:    printf( "#%s", atom_text( test->name ) ); break;
        case ST_CLASS: printf( ".%s", atom_text( test->name ) ); break;
        case ST_ATTR:
            printf( "[%s%s%s%s]", atom_text( test->name ), ops[test->op & 0x7F],
                    test->arg.value ? test->arg.value : "", (test->op & AO_NOCASE) ? " i" : "" );
            break;
        case ST_NOT:
        case ST_IS:
            printf( test->kind == ST_NOT ? ":not(" : ":is(" );
            print_selector( test->arg.sub );
            printf( ")" );
            break;
        case ST_NTH:
            printf( ":nth%d(%dn+%d", test->op, test->nth_a, test->nth_b );
            if ( test->arg.sub != NULL ) {
                printf( " of " );
                print_selector( test->arg.sub );
            }
            printf( ")" );
            break;
        default:
            printf( ":pc%d", test->op );
            break;
        }
    }
}

static void print_selector( const SELECTOR *selector )
{
    for ( ; selector != NULL; selector = selector->next ) {
        print_compound( selector->subject );
        if ( selector->pseudo != PE_NONE ) {
            printf( "::pe%d", selector->pseudo );
        }
        printf( " {%06lX}%s", (unsigned long)selector->specificity, selector->next ? ", " : "" );
    }
}

static int cmd_sel( const char *text )
{
    ARENA    *arena = arena_new( 4096 );
    SELECTOR *selector = css_parse_selectors( arena, text, strlen( text ) );

    printf( "%s -> ", text );
    if ( selector == NULL ) {
        printf( "not understood" );
    } else {
        print_selector( selector );
    }
    printf( "\n" );
    arena_free( arena );
    return 0;
}

static void chain_stats( RULE *const *table, const char *name )
{
    unsigned int slot, total = 0, longest = 0, used = 0;

    for ( slot = 0; slot < SHEET_HASH; slot++ ) {
        unsigned int length = 0;
        const RULE  *rule;

        for ( rule = table[slot]; rule != NULL; rule = rule->next ) {
            length++;
        }
        total += length;
        used += length > 0;
        if ( length > longest ) {
            longest = length;
        }
    }
    printf( "  by %-6s %5u rules in %3u chains, longest %u\n", name, total, used, longest );
}

static SHEET *load_sheet( const char *path, ARENA **arena )
{
    unsigned int len;
    char        *text = read_file( path, &len );
    SHEET       *sheet = sheet_parse( text, len, arena );

    free( text );
    return sheet;
}

static int cmd_css( const char *path, int width, int height )
{
    ARENA       *arena = NULL;
    OOMTRAP      trap;
    SHEET       *sheet;
    const RULE  *rule;
    const IMPORT *import;
    unsigned int count = 0, holds = 0, slot, pass;
    unsigned int before = heap_in_use();
    clock_t      start = clock();

    if ( oom_enter( &trap ) ) {
        arena_free( arena );
        fprintf( stderr, "CERHOST: the sheet is too big\n" );
        return 1;
    }
    sheet = load_sheet( path, &arena );
    oom_leave( &trap );
    printf( "%u rules, %u dropped, arena %u bytes, %ld ms, hover %d\n", sheet->nrules, sheet->dropped,
            arena_used( arena ), (long)((clock() - start) * 1000 / CLOCKS_PER_SEC), sheet->has_hover );
    chain_stats( sheet->by_id, "id" );
    chain_stats( sheet->by_class, "class" );
    chain_stats( sheet->by_attr, "attr" );
    chain_stats( sheet->by_tag, "tag" );
    for ( rule = sheet->any; rule != NULL; rule = rule->next ) {
        count++;
    }
    printf( "  any       %5u rules\n", count );
    for ( import = sheet->imports; import != NULL; import = import->next ) {
        printf( "  import %s%s\n", import->url, media_holds( import->media, width, height ) ? "" : " (not now)" );
    }
    count = 0;
    for ( pass = 0; pass < 5; pass++ ) {
        RULE *const *table = pass == 0 ? sheet->by_id : pass == 1 ? sheet->by_class :
                             pass == 2 ? sheet->by_attr : pass == 3 ? sheet->by_tag : &sheet->any;

        for ( slot = 0; slot < (pass == 4 ? 1U : SHEET_HASH); slot++ ) {
            for ( rule = table[slot]; rule != NULL; rule = rule->next ) {
                count++;
                holds += media_holds( rule->media, width, height );
            }
        }
    }
    printf( "  at %dx%d: %u of %u rules stand\n", width, height, holds, count );
    sheet_free( sheet );
    printf( "heap before %u, after %u\n", before, heap_in_use() );
    return 0;
}

static void print_clen( const char *name, const CLEN *len )
{
    if ( len->kind == L_LEN && len->pct == 0 ) {
        if ( len->px != 0 ) {
            printf( " %s=%ld", name, (long)len->px );
        }
    } else if ( len->kind == L_LEN ) {
        printf( " %s=%ld+%.2f%%", name, (long)len->px, len->pct / 32.0 );
    } else if ( len->kind != L_AUTO && len->kind != L_NONE && len->kind != L_NORMAL ) {
        printf( " %s=k%d:%ld", name, len->kind, (long)len->px );
    }
}

static void dump_style( const NODE *node, int depth )
{
    const STYLE *style = node->style;
    const NODE  *child;

    if ( node->type == NODE_ELEMENT && style != NULL ) {
        const INHERIT *inh = style->inh;

        printf( "%*s<%s", depth * 2, "", atom_text( node->tag ) );
        if ( node->id != 0 ) {
            printf( "#%s", atom_text( node->id ) );
        }
        if ( node->nclasses > 0 ) {
            printf( ".%s", atom_text( node->classes[0] ) );
        }
        printf( "> %s", keyword_text( style->display ) );
        if ( style->display != KW_none ) {
            printf( " %.1fpx/%d %s #%06lX", inh->font_size / 65536.0, inh->font_weight, inh->fonts,
                    (unsigned long)(inh->color & 0xFFFFFF) );
            if ( style->background_color >> 24 ) {
                printf( " bg=#%06lX", (unsigned long)(style->background_color & 0xFFFFFF) );
            }
            if ( style->position != KW_static ) {
                printf( " %s", keyword_text( style->position ) );
            }
            if ( style->floats != KW_none ) {
                printf( " float-%s", keyword_text( style->floats ) );
            }
            print_clen( "w", &style->width );
            print_clen( "h", &style->height );
            print_clen( "mt", &style->margin[0] );
            print_clen( "mr", &style->margin[1] );
            print_clen( "mb", &style->margin[2] );
            print_clen( "ml", &style->margin[3] );
            print_clen( "pt", &style->padding[0] );
            print_clen( "pl", &style->padding[3] );
            if ( style->border_width[0] || style->border_width[3] ) {
                printf( " b=%d,%d", style->border_width[0], style->border_width[3] );
            }
            if ( inh->decorations ) {
                printf( " deco=%d", inh->decorations );
            }
            if ( node->before != NULL ) {
                printf( " ::before" );
            }
            if ( node->after != NULL ) {
                printf( " ::after" );
            }
        }
        printf( "\n" );
        if ( style->display == KW_none ) {
            return;
        }
    }
    for ( child = node->first; child != NULL; child = child->next ) {
        dump_style( child, depth + (node->type == NODE_ELEMENT) );
    }
}

static int cmd_style( const char *page, const char *css, int width, int height, int dump )
{
    static STYLER styler;
    ARENA       *sheet_arenas[SHEETS_MAX];
    unsigned int len, index, before = heap_in_use(), nodes = 0, none = 0;
    char        *text = read_file( page, &len );
    ARENA       *doc_arena = NULL;
    DOC         *doc = html_parse( text, len, &doc_arena );
    NODE        *node;
    BUF          inner;
    clock_t      start;
    int          pass;

    styler.doc = doc;
    styler.width = width;
    styler.height = height;
    /* the sheet named, then the page's own <style>s */
    if ( css[0] != '-' ) {
        styler.sheets[styler.nsheets] = load_sheet( css, &sheet_arenas[styler.nsheets] );
        styler.nsheets++;
    }
    for ( node = doc->root; node != NULL; node = node_after( node, doc->root ) ) {
        if ( node->type == NODE_ELEMENT && node->tag == A_style && styler.nsheets < SHEETS_MAX ) {
            buf_init( &inner );
            node_text( node, &inner );
            styler.sheets[styler.nsheets] = sheet_parse( (const char *)inner.data, inner.len,
                                                         &sheet_arenas[styler.nsheets] );
            styler.nsheets++;
            buf_free( &inner );
        }
    }
    style_ua_sheet();
    start = clock();
    for ( pass = 0; pass < 10; pass++ ) {
        style_document( &styler );
        if ( pass < 9 ) {
            arena_free( styler.arena );
        }
    }
    for ( node = doc->root; node != NULL; node = node_after( node, doc->root ) ) {
        if ( node->type == NODE_ELEMENT ) {
            nodes++;
            none += node->style == NULL || node->style->display == KW_none;
        }
    }
    if ( dump ) {
        dump_style( doc->root, 0 );
    }
    printf( "%u of %u elements styled (%u share their parent's text style), %u not shown\n", styler.elements,
            nodes, styler.shared, none );
    printf( "styles %u bytes, %ld ms a pass, %u sheets\n", arena_used( styler.arena ),
            (long)((clock() - start) * 100 / CLOCKS_PER_SEC), styler.nsheets );
    arena_free( styler.arena );
    for ( index = 0; index < styler.nsheets; index++ ) {
        arena_free( sheet_arenas[index] );
    }
    arena_free( doc_arena );
    style_done();
    free( text );
    printf( "heap before %u, after %u\n", before, heap_in_use() );
    return 0;
}

/* ------------------------------------------------------------------ */
/* a page laid out                                                     */
/* ------------------------------------------------------------------ */
static const char *const kind_names[] = { "block", "inline", "text", "br", "object", "marker" };

static void dump_boxes( const BOX *box, int depth )
{
    const BOX  *child;
    const LINE *line;
    const FRAG *frag;

    printf( "%*s%s", depth * 2, "", kind_names[box->kind] );
    if ( box->node != NULL && box->node->type == NODE_ELEMENT ) {
        printf( " <%s>", atom_text( box->node->tag ) );
        if ( box->node->id != 0 ) {
            printf( "#%s", atom_text( box->node->id ) );
        }
        if ( box->node->nclasses > 0 ) {
            printf( ".%s", atom_text( box->node->classes[0] ) );
        }
    }
    if ( box->flags & BF_ANON ) {
        printf( " (made)" );
    }
    if ( box->flags & BF_PSEUDO ) {
        printf( " (%s)", (box->flags & BF_AFTER) ? "after" : "before" );
    }
    if ( box->kind == BK_TEXT ) {
        printf( " \"%.*s\"%s\n", (int)(box->u.text.len > 30 ? 30 : box->u.text.len), box->u.text.chars,
                box->u.text.len > 30 ? "..." : "" );
        return;
    }
    if ( box->kind != BK_INLINE && box->kind != BK_BREAK ) {
        printf( " %s%s%s%ld,%ld %ldx%ld", (box->flags & BF_FLOAT) ? "float " : "", (box->flags & BF_ABS) ? "abs " : "",
                (box->flags & BF_BFC) ? "" : "", (long)box->x, (long)box->y, (long)box->w, (long)box->h );
        if ( box->kind == BK_BLOCK && box->display != KW_block ) {
            printf( " [%s]", box->display == KW_table ? "table" : box->display == KW_table_row ? "row"
                    : box->display == KW_table_cell ? "cell" : box->display == KW_flex ? "flex"
                    : box->display == KW_inline_block ? "inline-block" : box->display == KW_list_item ? "item"
                    : "other" );
        }
    }
    printf( "\n" );
    for ( line = box->lines; line != NULL; line = line->next ) {
        printf( "%*sline %ld,%ld %ldx%ld:", depth * 2 + 2, "", (long)line->x, (long)line->y, (long)line->w,
                (long)line->h );
        for ( frag = line->frags; frag != NULL; frag = frag->next ) {
            if ( frag->kind == FR_TEXT ) {
                printf( " \"%.*s\"@%ld", (int)(frag->len > 24 ? 24 : frag->len),
                        frag->box->u.text.chars + frag->start, (long)frag->x );
            } else if ( frag->kind == FR_BOX ) {
                printf( " [box]@%ld", (long)frag->x );
            }
        }
        printf( "\n" );
    }
    for ( child = box->first; child != NULL; child = child->next ) {
        dump_boxes( child, depth + 1 );
    }
}

static int cmd_render( const char *page, const char *css, int width, int height, const char *out, int colors )
{
    static STYLER styler;
    static LAYOUT lay;
    ARENA       *sheet_arenas[SHEETS_MAX];
    unsigned int len, index, before = heap_in_use();
    char        *text = read_file( page, &len );
    ARENA       *doc_arena = NULL;
    DOC         *doc = html_parse( text, len, &doc_arena );
    NODE        *node;
    BUF          inner;
    clock_t      start;
    long         style_ms, layout_ms, paint_ms = 0;
    int          tall;

    styler.doc = doc;
    styler.width = width;
    styler.height = height;
    if ( css[0] != '-' ) {
        styler.sheets[styler.nsheets] = load_sheet( css, &sheet_arenas[styler.nsheets] );
        styler.nsheets++;
    }
    for ( node = doc->root; node != NULL; node = node_after( node, doc->root ) ) {
        if ( node->type == NODE_ELEMENT && node->tag == A_style && styler.nsheets < SHEETS_MAX ) {
            buf_init( &inner );
            node_text( node, &inner );
            styler.sheets[styler.nsheets] = sheet_parse( (const char *)inner.data, inner.len,
                                                         &sheet_arenas[styler.nsheets] );
            styler.nsheets++;
            buf_free( &inner );
        }
    }
    font_init();
    start = clock();
    style_document( &styler );
    style_ms = (long)((clock() - start) * 1000 / CLOCKS_PER_SEC);

    lay.doc = doc;
    lay.owner = NULL;
    lay.view_w = width;
    lay.view_h = height;
    start = clock();
    layout_document( &lay );
    layout_ms = (long)((clock() - start) * 1000 / CLOCKS_PER_SEC);
    printf( "page %ld x %ld, %u boxes, %u lines, layout %u bytes\n", (long)lay.doc_w, (long)lay.doc_h, lay.boxes,
            lay.lines, arena_used( lay.arena ) );
    if ( out == NULL ) {
        if ( lay.root != NULL ) {
            dump_boxes( lay.root, 0 );
        }
    } else {
        tall = (int)(lay.doc_h < height ? height : lay.doc_h > 12000 ? 12000 : lay.doc_h);
        if ( !hgfx_open( (int)(lay.doc_w > 4000 ? 4000 : lay.doc_w), tall, colors ) ) {
            fprintf( stderr, "CERHOST: no memory for the picture\n" );
            return 1;
        }
        start = clock();
        paint_document( &lay, 0, 0, 0, 0, 0, 0, gfx_width - 1, gfx_height - 1 );
        paint_ms = (long)((clock() - start) * 1000 / CLOCKS_PER_SEC);
        if ( !hgfx_save( out ) ) {
            fprintf( stderr, "CERHOST: cannot write %s\n", out );
        }
        hgfx_close();
    }
    printf( "styles %ld ms, layout %ld ms, drawing %ld ms; heap at its most %u\n", style_ms, layout_ms, paint_ms,
            heap_in_use() );
    arena_free( lay.arena );
    arena_free( styler.arena );
    for ( index = 0; index < styler.nsheets; index++ ) {
        arena_free( sheet_arenas[index] );
    }
    arena_free( doc_arena );
    style_done();
    font_done();
    free( text );
    printf( "heap before %u, after %u\n", before, heap_in_use() );
    return 0;
}

static void show_dropped( const char *text, unsigned int len )
{
    printf( "dropped: %.*s\n", (int)(len > 150 ? 150 : len), text );
}

static int cmd_any( const char *path )
{
    ARENA      *arena = NULL;
    SHEET      *sheet;
    const RULE *rule;

    css_dropped = show_dropped;
    sheet = load_sheet( path, &arena );
    for ( rule = sheet->any; rule != NULL; rule = rule->next ) {
        print_compound( rule->selector->subject );
        printf( "::pe%d\n", rule->selector->pseudo );
    }
    sheet_free( sheet );
    return 0;
}

static int cmd_match( const char *page, const char *css, int width, int height )
{
    static const RULE *found[512];
    unsigned int len, total = 0, most = 0, elements = 0, count;
    char        *text = read_file( page, &len );
    ARENA       *doc_arena = NULL, *css_arena = NULL;
    DOC         *doc = html_parse( text, len, &doc_arena );
    SHEET       *sheet = load_sheet( css, &css_arena );
    NODE        *node;
    clock_t      start = clock();
    int          pass;

    for ( pass = 0; pass < 10; pass++ ) {
        total = 0;
        elements = 0;
        for ( node = doc->root; node != NULL; node = node_after( node, doc->root ) ) {
            if ( node->type != NODE_ELEMENT ) {
                continue;
            }
            count = sheet_match( sheet, node, PE_ANY, NULL, width, height, found, 512 );
            total += count;
            elements++;
            if ( count > most ) {
                most = count;
            }
        }
    }
    printf( "%u elements, %u rules matched, most for one %u, %ld ms a pass\n", elements, total, most,
            (long)((clock() - start) * 100 / CLOCKS_PER_SEC) );
    sheet_free( sheet );
    arena_free( doc_arena );
    free( text );
    return 0;
}

/* one line of type with its baseline at "y"; the line's height */
static int text_line( const char *families, int size, int weight, int italic, int x, int y, const char *text,
                      int fg, int bg )
{
    FONT *font = font_get( NULL, families, (FIX)size << 16, weight, italic );
    int   ascent, descent, gap;

    font_metrics( font, &ascent, &descent, &gap );
    font_draw( font, x, y + ascent, text, (unsigned int)strlen( text ), 0, fg, bg );
    return ascent + descent + gap;
}

static int cmd_text( const char *out, int colors, const char *family )
{
    static const char *const kinds[6] = {
        "serif\0", "sans-serif\0", "monospace\0", FONT_OWN_SERIF "\0", FONT_OWN_SANS "\0", FONT_OWN_MONO "\0" };
    static const int sizes[8] = { 9, 11, 13, 15, 18, 24, 32, 48 };
    static const char sample[] = "The quick brown fox jumps over the lazy dog. 0123456789 (&@#$%) [Vogons]";
    char         list[80];
    unsigned int before = heap_in_use(), kind, index;
    int          ypos = 6, black, white, navy, width;
    clock_t      start;
    FONT        *font;

    if ( !hgfx_open( 1000, 1500, colors ) ) {
        return 1;
    }
    font_init();
    black = gfx_rgb( 0x000000 );
    white = gfx_rgb( 0xFFFFFF );
    navy = gfx_rgb( 0x000080 );
    gfx_rect( 0, 0, gfx_width, gfx_height, white );
    start = clock();
    for ( kind = 0; kind < 6; kind++ ) {
        const char *families = kinds[kind];

        if ( family != NULL && kind == 0 ) {
            /* the family asked for, in the list's form: lower case, ended twice */
            memset( list, 0, sizeof( list ) );
            for ( index = 0; index < sizeof( list ) - 2 && family[index] != 0; index++ ) {
                list[index] = (char)ch_lower( (uint8_t)family[index] );
            }
            families = list;
        }
        ypos += text_line( families, 15, 400, 0, 8, ypos, sample, black, white );
        ypos += text_line( families, 15, 700, 0, 8, ypos, sample, black, white );
        ypos += text_line( families, 15, 400, 1, 8, ypos, sample, black, white );
        ypos += text_line( families, 15, 700, 1, 8, ypos, sample, black, white );
        ypos += text_line( families, 15, 400, 0, 8, ypos,
                           "\xC3\x9Cn\xC3\xAF" "c\xC3\xB6" "d\xC3\xA9 \xE2\x80\x94 \xE2\x80\x9Cquotes\xE2\x80\x9D "
                           "\xE2\x82\xAC \xC2\xA9 \xC2\xAB\xC2\xBB \xE2\x80\xA2 \xE2\x86\x92 \xC5\x81\xC3\xB3" "d\xC5\xBA",
                           black, white );
        for ( index = 0; index < 8; index++ ) {
            ypos += text_line( families, sizes[index], 400, 0, 8, ypos, "Hamburgefonstiv 0123 AaBbGgQqRr", black, white );
        }
        ypos += 6;
    }
    /* over a color, and over what is there already */
    gfx_rect( 0, ypos, gfx_width, 60, navy );
    text_line( "sans-serif\0", 18, 400, 0, 8, ypos + 4, "White on navy, with the background given", white, navy );
    text_line( "sans-serif\0", 18, 400, 0, 8, ypos + 30, "Yellow on navy, mixed with what is there", gfx_rgb( 0xFFFF00 ),
               -1 );
    printf( "drawn in %ld ms\n", (long)((clock() - start) * 1000 / CLOCKS_PER_SEC) );

    /* measuring agrees with itself, and a second drawing comes from
       the shapes that are kept */
    font = font_get( NULL, "sans-serif\0", (FIX)15 << 16, 400, 0 );
    width = font_width( font, sample, (unsigned int)strlen( sample ), 0 );
    printf( "sample is %d pixels wide at 15; with 1 more a letter %d; size %d\n", width,
            font_width( font, sample, (unsigned int)strlen( sample ), 1 ), font_size( font ) );
    printf( "heap with the shapes %u", heap_in_use() );
    font_reclaim();
    printf( ", without %u", heap_in_use() );
    if ( !hgfx_save( out ) ) {
        fprintf( stderr, "CERHOST: cannot write %s\n", out );
    }
    font_done();
    hgfx_close();
    printf( ", at the end %u (before %u)\n", heap_in_use(), before );
    return 0;
}

/* ------------------------------------------------------------------ */
/* url: a reference against a base, and the parts of the result        */
/* ------------------------------------------------------------------ */
static int cmd_url( const char *base, const char *ref )
{
    char    *whole = base[0] ? url_resolve( base, ref ) : url_typed( ref );
    URLPARTS parts;
    char     path[PATH_LEN];

    if ( whole == NULL ) {
        printf( "no memory\n" );
        return 1;
    }
    printf( "%s\n", whole );
    if ( url_split( whole, &parts ) ) {
        printf( "  host \"%.*s\" port %u path \"%.*s\"", (int)parts.host_len, parts.host, parts.port,
                (int)parts.path_len, parts.path );
        if ( parts.query ) printf( " query \"%.*s\"", (int)parts.query_len, parts.query );
        if ( parts.frag ) printf( " fragment \"%.*s\"", (int)parts.frag_len, parts.frag );
        printf( " request \"%.*s\"\n", (int)parts.request_len, parts.path );
        if ( url_to_path( whole, path, sizeof( path ) ) ) printf( "  file %s\n", path );
    }
    xfree( whole );
    return 0;
}

/* ------------------------------------------------------------------ */
/* form: a page's forms filled to the limit, sent and put back         */
/* ------------------------------------------------------------------ */
static int cmd_form( const char *path )
{
    static const char words[] = "ten bytes ";
    unsigned int len, before = heap_in_use(), sent = 0;
    char        *text = read_file( path, &len );
    ARENA       *arena = NULL;
    OOMTRAP      trap;
    DOC         *doc;
    CONTROL     *controls = NULL, *ctl;
    NODE        *node, *option, *last;

    if ( oom_enter( &trap ) ) {
        forms_free( &controls );
        arena_free( arena );
        fprintf( stderr, "CERHOST: the page is too big\n" );
        return 1;
    }
    doc = html_parse( text, len, &arena );
    for ( node = doc->root; node != NULL; node = node_after( node, doc->root ) ) {
        int kind = node->type == NODE_ELEMENT ? form_kind( node ) : FK_NONE;

        if ( kind == FK_FIELD || kind == FK_AREA ) {
            unsigned int had, now;

            ctl = form_control( &controls, node );
            if ( ctl == NULL ) {
                printf( "no memory for a field\n" );
                continue;
            }
            had = ctl->text.len;
            while ( form_insert( ctl, words, 10 ) ) {
            }
            while ( form_insert( ctl, "x", 1 ) ) {
            }
            now = ctl->text.len;
            form_move( ctl, FM_HOME );
            form_move( ctl, FM_DELETE );
            form_move( ctl, FM_END );
            form_move( ctl, FM_BACK );
            form_move( ctl, FM_LEFT );
            form_move( ctl, FM_RIGHT );
            form_insert( ctl, "\xC3\xA9", 2 );
            printf( "%s \"%s\": had %u bytes, took %u, holds %u, caret %u\n", kind == FK_AREA ? "area" : "field",
                    node_attr( node, A_name ) ? node_attr( node, A_name ) : "", had, now, ctl->text.len, ctl->caret );
        } else if ( kind == FK_CHECK || kind == FK_RADIO ) {
            form_click( node, doc->root );
        } else if ( kind == FK_SELECT ) {
            last = NULL;
            for ( option = node_after( node, node ); option != NULL; option = node_after( option, node ) ) {
                if ( option->type == NODE_ELEMENT && option->tag == A_option ) last = option;
            }
            if ( last != NULL ) form_choose( &controls, node, last );
        }
    }
    for ( node = doc->root; node != NULL; node = node_after( node, doc->root ) ) {
        int kind = node->type == NODE_ELEMENT ? form_kind( node ) : FK_NONE;

        if ( ( kind == FK_SUBMIT || kind == FK_IMAGE ) && node->form != NULL ) {
            char *url = NULL, type[96];
            BUF   body;
            int   how;

            buf_init( &body );
            how = form_submit( node->form, node, doc->root, "http://host.test/dir/page.htm", 3, 4, &url, &body,
                               type, sizeof( type ) );
            printf( "sent %d: address %u bytes, body %u bytes%s%s\n", how, url ? (unsigned int)strlen( url ) : 0,
                    body.len, how == 2 ? ", " : "", how == 2 ? type : "" );
            if ( url != NULL ) xfree( url );
            buf_free( &body );
            sent++;
        }
    }
    for ( node = doc->root; node != NULL; node = node_after( node, doc->root ) ) {
        if ( node->type == NODE_ELEMENT && node->tag == A_form ) form_reset( &controls, node, doc->root );
    }
    for ( ctl = controls, len = 0; ctl != NULL; ctl = ctl->next ) {
        len++;
    }
    printf( "%u sent, %u controls kept after the forms were put back\n", sent, len );
    oom_leave( &trap );
    forms_free( &controls );
    arena_free( arena );
    free( text );
    printf( "heap before %u, after %u\n", before, heap_in_use() );
    return 0;
}

/* ------------------------------------------------------------------ */
/* image: a picture file decoded and drawn over a checked background   */
/* ------------------------------------------------------------------ */
static int cmd_image( const char *path, const char *out, int want_w, int want_h, int colors )
{
    unsigned int len, before = heap_in_use();
    char        *data = read_file( path, &len );
    int          width = 0, height = 0, refused = 0, kind, x, y;
    PIXMAP      *map;
    clock_t      start;

    kind = image_info( (const uint8_t *)data, len, &width, &height );
    printf( "kind %d, %d x %d\n", kind, width, height );
    start = clock();
    map = image_decode( (const uint8_t *)data, len, want_w, want_h, colors, &refused );
    if ( map == NULL ) {
        printf( "not decoded: %s\n", refused ? "refused" : "no memory" );
        free( data );
        return 1;
    }
    printf( "decoded %d x %d, %s, %u bytes, %ld ms\n", map->width, map->height, map->alpha ? "with clear parts" : "solid",
            pixmap_bytes( map ), (long)( ( clock() - start ) * 1000 / CLOCKS_PER_SEC ) );
    if ( !hgfx_open( map->width + 16, map->height + 16, colors ) ) {
        printf( "no memory for the picture\n" );
        return 1;
    }
    for ( y = 0; y < map->height + 16; y += 8 ) {
        for ( x = 0; x < map->width + 16; x += 8 ) {
            gfx_rect( x, y, 8, 8, ( ( x ^ y ) & 8 ) ? 7 : 15 );
        }
    }
    pixmap_draw( map, 8, 8, 0, 0, map->width + 15, map->height + 15 );
    hgfx_save( out );
    hgfx_close();
    pixmap_free( map );
    free( data );
    printf( "heap before %u, after %u\n", before, heap_in_use() );
    return 0;
}

/* ------------------------------------------------------------------ */
/* fetch: addresses fetched, all at once, and what came of each        */
/* ------------------------------------------------------------------ */
static int cmd_fetch( int count, char **urls, int flags, const char *save, const char *post )
{
    static const char *const states[] = { "waiting", "lookup", "connect", "sending", "reply", "receiving", "done", "failed" };
    FETCH       *list[16];
    int          last[16], i, rounds;
    unsigned int before = heap_in_use();
    uint32_t     start;
    char         text[200];

    if ( count > 16 ) count = 16;
    fetch_start();
    printf( "cache in %s, %u K held\n", cache_dir() ? cache_dir() : "(none)", cache_kbytes() );
    start = net_clock();
    for ( i = 0; i < count; i++ ) {
        char *whole = url_typed( urls[i] );

        if ( post ) {
            list[i] = fetch_post( whole, NULL, "application/x-www-form-urlencoded", (const uint8_t *)post,
                                  (unsigned int)strlen( post ), NULL );
        } else {
            list[i] = fetch_get( whole, NULL, flags | ( i == 0 ? FF_PAGE : 0 ), NULL );
        }
        last[i] = -1;
        xfree( whole );
    }
    for ( rounds = 0; fetch_active() && net_since( start ) < 6000; rounds++ ) {
        fetch_poll();
        for ( i = 0; i < count; i++ ) {
            if ( list[i] && list[i]->state != last[i] ) {
                last[i] = list[i]->state;
                printf( "  [%d] %s at %u\n", i, states[last[i]], (unsigned int)net_since( start ) );
            }
        }
        Sleep( 1 );
    }
    for ( i = 0; i < count; i++ ) {
        FETCH *fetch = list[i];

        if ( fetch == NULL ) continue;
        if ( fetch->state == FS_DONE ) {
            printf( "[%d] %s\n    status %d, %u bytes, \"%s\" charset \"%s\"%s\n", i, fetch->url, fetch->status,
                    fetch->body.len, fetch->mime, fetch->charset, fetch->from_cache ? ", from the cache" : "" );
            if ( i == 0 && save ) {
                FILE *file = fopen( save, "wb" );

                if ( file ) {
                    fwrite( fetch->body.data, 1, fetch->body.len, file );
                    fclose( file );
                }
            } else if ( fetch->body.len < 200 && fetch->mime[0] == 't' ) {
                printf( "    %s\n", (const char *)fetch->body.data );
            }
        } else {
            fetch_error_text( fetch, text, sizeof( text ) );
            printf( "[%d] %s\n    %s: %s\n", i, fetch->url, states[fetch->state], text );
        }
        fetch_free( fetch );
    }
    fetch_stop();
    printf( "heap before %u, after %u\n", before, heap_in_use() );
    return 0;
}

/* ------------------------------------------------------------------ */
/* page: an address opened as the browser opens it, and drawn whole    */
/* ------------------------------------------------------------------ */
static int page_settle( PAGE *page, uint32_t limit, int loud )
{
    static const char *const states[] = { "loading", "styles", "fonts", "shown", "file" };
    uint32_t start = net_clock();
    char     status[160], shown[160];
    int      seen = 0, state = -1;

    shown[0] = 0;
    while ( net_since( start ) < limit ) {
        int changes;

        fetch_poll();
        changes = page_poll( page );
        seen |= changes;
        if ( loud ) {
            if ( page->state != state ) {
                state = page->state;
                printf( "  %s at %u\n", states[state], (unsigned int)net_since( start ) );
            }
            page_status( page, status, sizeof( status ) );
            if ( strcmp( status, shown ) != 0 ) {
                strcpy( shown, status );
                printf( "    \"%s\"\n", status );
            }
            if ( changes & PG_LAYOUT ) {
                printf( "  layout at %u: %ld x %ld, took %u\n", (unsigned int)net_since( start ), (long)page->lay.doc_w,
                        (long)page->lay.doc_h, (unsigned int)page->laid_took );
            }
        }
        if ( page->state == PS_FILE || ( page->state == PS_SHOWN && !page_busy( page ) ) ) {
            break;
        }
        Sleep( 1 );
    }
    return seen;
}

static void fetch_print( const FETCH *fetch )
{
    printf( "%s %d e%d/%d %u%s %.100s\n", fetch->state == FS_DONE ? "done" : "FAILED", fetch->status, fetch->error,
            fetch->reason, fetch->body.len, fetch->from_cache ? " cache" : "", fetch->url );
}

static int cmd_page( const char *address, const char *out, int width, int height, int colors, int flags )
{
    unsigned int before = heap_in_use();
    char        *whole = url_typed( address ), *link;
    PAGE        *page;
    int          round, tall;
    int32_t      where = 0;

    fetch_start();
    if ( getenv( "CERLOG" ) != NULL ) {
        fetch_seen = fetch_print;       /* every fetch as it ends */
    }
    font_init();
    pages_start();
    page = page_open( whole, NULL, flags, width, height );
    xfree( whole );
    if ( page == NULL ) {
        printf( "no memory\n" );
        return 1;
    }
    page_settle( page, 12000, 1 );
    printf( "address %s\ntitle \"%s\"%s\n", page->url, page_title( page ) ? page_title( page ) : "",
            page->failed ? " (Cerulean's own page)" : "" );
    if ( page->state == PS_FILE ) {
        printf( "a file: %u bytes of \"%s\"\n", page->fetch->body.len, page->fetch->mime );
    } else {
        printf( "page %ld x %ld, %u boxes, %u pictures\n", (long)page->lay.doc_w, (long)page->lay.doc_h, page->lay.boxes,
                page->npictures );
        if ( page->target != NULL && page_anchor( page, page->target, &where ) ) {
            printf( "\"#%s\" is %ld down\n", page->target, (long)where );
        }
        if ( page->lay.root != NULL ) {
            /* the first link there is, to see that an address comes of it */
            NODE *node;

            for ( node = page->doc->root; node != NULL; node = node_after( node, page->doc->root ) ) {
                if ( node->type == NODE_ELEMENT && node->tag == A_a && node->box != NULL &&
                     ( link = page_link( page, node->box ) ) != NULL ) {
                    printf( "first link: %s\n", link );
                    xfree( link );
                    break;
                }
            }
        }
        tall = (int)( page->lay.doc_h < height ? height : page->lay.doc_h > 12000 ? 12000 : page->lay.doc_h );
        if ( !hgfx_open( (int)( page->lay.doc_w > 4000 ? 4000 : page->lay.doc_w < width ? width : page->lay.doc_w ), tall,
                         colors ) ) {
            printf( "no memory for the picture\n" );
        } else {
            /* pictures are made as they are drawn, and one whose file was
               let go is asked for again: drawn until nothing changes */
            for ( round = 0; round < 6; round++ ) {
                page_paint( page, 0, 0, 0, 0, gfx_width - 1, gfx_height - 1 );
                if ( !( page_settle( page, 3000, 0 ) & ( PG_PAINT | PG_LAYOUT ) ) ) {
                    break;
                }
            }
            printf( "drawn %d time%s; heap at its most %u\n", round + 1, round ? "s" : "", heap_in_use() );
            if ( !hgfx_save( out ) ) {
                printf( "cannot write %s\n", out );
            }
            hgfx_close();
        }
    }
    page_free( page );
    pages_stop();
    style_done();
    font_done();
    fetch_stop();
    printf( "heap before %u, after %u\n", before, heap_in_use() );
    return 0;
}

int main( int argc, char **argv )
{
    sys_init();
    atoms_init();
    if ( !css_tables_ok() || !style_tables_ok() ) {
        fprintf( stderr, "CERHOST: CSSPROP.C's tables are out of order\n" );
        return 3;
    }
    if ( argc >= 3 && strcmp( argv[1], "css" ) == 0 ) {
        return cmd_css( argv[2], argc >= 5 ? atoi( argv[3] ) : 800, argc >= 5 ? atoi( argv[4] ) : 600 );
    }
    if ( argc >= 3 && strcmp( argv[1], "any" ) == 0 ) {
        return cmd_any( argv[2] );
    }
    if ( argc >= 4 && strcmp( argv[1], "decl" ) == 0 ) {
        return cmd_decl( argv[2], argv[3] );
    }
    if ( argc >= 3 && strcmp( argv[1], "sel" ) == 0 ) {
        return cmd_sel( argv[2] );
    }
    if ( argc >= 4 && strcmp( argv[1], "style" ) == 0 ) {
        return cmd_style( argv[2], argv[3], argc >= 6 ? atoi( argv[4] ) : 800, argc >= 6 ? atoi( argv[5] ) : 600,
                          argc >= 7 );
    }
    if ( argc >= 4 && strcmp( argv[1], "match" ) == 0 ) {
        return cmd_match( argv[2], argv[3], argc >= 6 ? atoi( argv[4] ) : 800, argc >= 6 ? atoi( argv[5] ) : 600 );
    }
    if ( argc >= 7 && strcmp( argv[1], "render" ) == 0 ) {
        return cmd_render( argv[2], argv[3], atoi( argv[4] ), atoi( argv[5] ), argv[6],
                           argc >= 8 ? atoi( argv[7] ) : 256 );
    }
    if ( argc >= 6 && strcmp( argv[1], "boxes" ) == 0 ) {
        return cmd_render( argv[2], argv[3], atoi( argv[4] ), atoi( argv[5] ), NULL, 256 );
    }
    if ( argc >= 3 && strcmp( argv[1], "text" ) == 0 ) {
        return cmd_text( argv[2], argc >= 4 ? atoi( argv[3] ) : 256, argc >= 5 ? argv[4] : NULL );
    }
    if ( argc >= 3 && strcmp( argv[1], "fetch" ) == 0 ) {
        return cmd_fetch( argc - 2, argv + 2, 0, NULL, NULL );
    }
    if ( argc >= 3 && strcmp( argv[1], "refetch" ) == 0 ) {
        return cmd_fetch( argc - 2, argv + 2, FF_RELOAD, NULL, NULL );
    }
    if ( argc >= 4 && strcmp( argv[1], "save" ) == 0 ) {
        return cmd_fetch( 1, argv + 3, 0, argv[2], NULL );
    }
    if ( argc >= 6 && ( strcmp( argv[1], "page" ) == 0 || strcmp( argv[1], "repage" ) == 0 ) ) {
        return cmd_page( argv[2], argv[3], atoi( argv[4] ), atoi( argv[5] ), argc >= 7 ? atoi( argv[6] ) : 256,
                         argv[1][0] == 'r' ? FF_RELOAD : 0 );
    }
    if ( argc >= 4 && strcmp( argv[1], "post" ) == 0 ) {
        return cmd_fetch( 1, argv + 3, 0, NULL, argv[2] );
    }
    if ( argc >= 4 && strcmp( argv[1], "url" ) == 0 ) {
        return cmd_url( argv[2], argv[3] );
    }
    if ( argc >= 4 && strcmp( argv[1], "image" ) == 0 ) {
        return cmd_image( argv[2], argv[3], argc >= 6 ? atoi( argv[4] ) : 0, argc >= 6 ? atoi( argv[5] ) : 0,
                          argc >= 7 ? atoi( argv[6] ) : 256 );
    }
    if ( argc >= 3 && strcmp( argv[1], "form" ) == 0 ) {
        return cmd_form( argv[2] );
    }
    if ( argc >= 3 && strcmp( argv[1], "dom" ) == 0 ) {
        return cmd_dom( argv[2] );
    }
    fprintf( stderr, "usage: CERHOST dom|form|css|decl|sel|any|style|match|text|render|boxes|url|image|fetch|refetch|save|post|page|repage ...\n" );
    return 2;
}
