/*
 * DRAW.C - CIRCLE, PAINT, DRAW, and the graphics GET and PUT.
 *
 * CIRCLE is QBasic's: a midpoint circle in the larger of the two radii,
 * the other axis scaled by the aspect and rounded, so its pixels are the
 * ones QBasic sets.  The default aspect is the screen's (4/3 of height
 * over width) worked out in single precision, which is why it is a hair
 * under 5/6 in SCREEN 13 - enough to decide which way a few pixels go.
 * An arc keeps the points whose angle is between the start and the end;
 * a negative angle draws a radius to that end too.
 *
 * GET AND PUT keep QBasic's array layout, because programs BSAVE what
 * GET made and work out array sizes from it: two words, the width in
 * bits and the height, then each row - a byte a pixel in SCREEN 13,
 * packed bits in SCREEN 1 and 2, and four planes a row in the EGA and
 * VGA modes.
 */
#include "qb.h"

int      gfx_width_px( void );
int      gfx_height_px( void );
int      gfx_colors( void );
uint8_t *gfx_page( int page );
int      gfx_active_page( void );
void     gfx_need( void );
void     gfx_point_arg( double x, double y, int step, double *lx, double *ly );
void     gfx_set_last( double x, double y );
void     gfx_last( double *x, double *y );
void     gfx_to_screen( double x, double y, int *sx, int *sy );
int      gfx_colour_arg( int32_t c, int given );
void     gfx_plot( int x, int y, int c );
int      gfx_get_px( int x, int y );
void     gfx_hline( int x0, int x1, int y, int c );
void     gfx_line( int x0, int y0, int x1, int y1, int c );
void     gfx_view_box( int *x1, int *y1, int *x2, int *y2 );
void     gfx_changed( int page, int x0, int y0, int x1, int y1 );
int      gfx_fg( void );

#define PI2     6.283185307179586

/* ------------------------------------------------------------------ */
/* CIRCLE                                                              */
/* ------------------------------------------------------------------ */

static int half_up( double v )
{
    return (int)fp_floor( v + 0.5 );
}

static double default_aspect( void )
{
    /* 4/3 of the height over the width, in 256ths: QBasic keeps it so,
       and a circle's rows (or a turned DRAW move) that fall on a half
       go the way that fraction takes them */
    unsigned int num = (unsigned int)gfx_height_px() * 4UL * 256UL, den = (unsigned int)gfx_width_px() * 3UL;

    return (double)((num + den / 2) / den) / 256.0;
}

/* is an angle (0 to 2*pi) on the arc from start to end? */
static int on_arc( double angle, double start, double end )
{
    if ( start <= end ) {
        return angle >= start && angle <= end;
    }
    return angle >= start || angle <= end;
}

static double angle_of( double x, double y )
{
    double a;

    if ( x == 0 ) {
        return y >= 0 ? PI2 / 4 : PI2 * 3 / 4;
    }
    a = fp_atn( y / x );
    if ( x < 0 ) {
        a += PI2 / 2;
    } else if ( y < 0 ) {
        a += PI2;
    }
    return a;
}

/* CIRCLE (x, y), r, colour, start, end, aspect: flags 1 STEP, 2 colour,
   4 start, 8 end, 16 aspect */
void rtf_CIRCLE( void )
{
    int flags = (int)POP_L();
    double aspect = POP_D(), end = POP_D(), start = POP_D();
    int32_t c = POP_L();
    double r = POP_D(), y = POP_D(), x = POP_D();
    int cx, cy, colour, arc, line_start = 0, line_end = 0, big, a, b, d;
    double rx, ry, sx_scale, sy_scale, ex, ey;
    int ix, iy;

    gfx_need();
    gfx_point_arg( x, y, flags & 1, &x, &y );
    colour = gfx_colour_arg( c, flags & 2 );
    if ( !(flags & 16) ) {
        aspect = default_aspect();
    }
    if ( r < 0 ) {
        vm_error( E_ILLEGAL_CALL );
    }
    arc = (flags & (4 | 8)) != 0;
    if ( !(flags & 4) ) {
        start = 0;
    }
    if ( !(flags & 8) ) {
        end = PI2;
    }
    if ( start < -PI2 || start > PI2 || end < -PI2 || end > PI2 ) {
        vm_error( E_ILLEGAL_CALL );
    }
    if ( start < 0 ) {
        line_start = 1;
        start = -start;
    }
    if ( end < 0 ) {
        line_end = 1;
        end = -end;
    }
    gfx_to_screen( x, y, &cx, &cy );
    /* the radius in pixels: the window's x scale applies */
    gfx_to_screen( x + r, y, &ix, &iy );
    r = (double)(ix - cx);
    if ( r < 0 ) {
        r = -r;
    }
    if ( DBL_BAD( aspect ) ) {
        vm_error( E_ILLEGAL_CALL );
    }
    if ( aspect < 0 ) {
        aspect = -aspect;
    }
    if ( aspect <= 1 ) {
        rx = r;
        ry = r * aspect;
        sx_scale = 1;
        sy_scale = aspect;
    } else {
        ry = r;
        rx = r / aspect;
        sx_scale = 1 / aspect;
        sy_scale = 1;
    }
    big = half_up( r );
    /* the midpoint circle in the larger radius, one octant, each point
       reflected eight ways and squashed by the aspect: a point's x is a
       or b times sx_scale, rounded, its sign put back after; its y a or b
       times sy_scale - four roundings a step, none for a scale of 1 */
    a = 0;
    b = big;
    d = 1 - big;
    while ( a <= b ) {
        static const signed char sign_x[8] = { 1, -1, 1, -1, 1, -1, 1, -1 };
        static const signed char sign_y[8] = { 1, 1, -1, -1, 1, 1, -1, -1 };
        int xa = sx_scale == 1 ? a : half_up( a * sx_scale );
        int xb = sx_scale == 1 ? b : half_up( b * sx_scale );
        int ya = sy_scale == 1 ? a : half_up( a * sy_scale );
        int yb = sy_scale == 1 ? b : half_up( b * sy_scale );
        int i;
        for ( i = 0; i < 8; i++ ) {
            /* (a, b), (-a, b), (a, -b), (-a, -b), then the same with b, a */
            int px = sign_x[i] * (i < 4 ? a : b), py = sign_y[i] * (i < 4 ? b : a);
            if ( arc && !on_arc( angle_of( (double)px, (double)py ), start, end ) ) {
                continue;
            }
            gfx_plot( cx + sign_x[i] * (i < 4 ? xa : xb), cy - sign_y[i] * (i < 4 ? yb : ya), colour );
        }
        if ( d < 0 ) {
            d += 2 * a + 3;
        } else {
            d += 2 * (a - b) + 5;
            b--;
        }
        a++;
    }
    if ( line_start ) {
        ex = rx * fp_cos( start );
        ey = ry * fp_sin( start );
        gfx_line( cx, cy, cx + half_up( ex ), cy - half_up( ey ), colour );
    }
    if ( line_end ) {
        ex = rx * fp_cos( end );
        ey = ry * fp_sin( end );
        gfx_line( cx, cy, cx + half_up( ex ), cy - half_up( ey ), colour );
    }
    gfx_set_last( x, y );
}

/* ------------------------------------------------------------------ */
/* PAINT                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    int16_t x0, y;
} SPAN;

static uint8_t *tile;
static int      tile_rows;
static int      tile_mode;

/* the colour a tile gives a pixel */
static int tile_colour( int x, int y )
{
    const uint8_t *row = tile + (y % tile_rows) * (tile_mode == 3 ? 4 : tile_mode == 4 ? 2 : 1);
    int bit;

    switch ( tile_mode ) {
    case 0:                                     /* a byte a pixel row: the colour */
        return row[0];
    case 1:                                     /* 2 bits a pixel, 4 to the byte */
        return (row[0] >> (6 - (x & 3) * 2)) & 3;
    case 2:                                     /* a bit a pixel */
        return (row[0] >> (7 - (x & 7))) & 1;
    }
    bit = 7 - (x & 7);
    if ( tile_mode == 4 ) {                     /* two planes (SCREEN 10) */
        return ((row[0] >> bit) & 1) | (((row[1] >> bit) & 1) << 1);
    }
    /* four planes */
    return ((row[0] >> bit) & 1) | (((row[1] >> bit) & 1) << 1)
         | (((row[2] >> bit) & 1) << 2) | (((row[3] >> bit) & 1) << 3);
}

/* PAINT (x, y), colour or tile$, border, background$: flags 1 STEP,
   2 paint given, 4 a tile, 8 border given, 16 background given */
void rtf_PAINT( void )
{
    int flags;
    STR *bgs, *tiles;
    int32_t border, c;
    double y, x;
    int w, h, sx, sy, fill, stop, vx1, vy1, vx2, vy2, nspans = 0, cap = 1024, page;
    uint8_t *seen, *pic, *row;
    SPAN *spans;

    gfx_need();                                 /* first: its error leaves the strings on the stack, released */
    flags = (int)POP_L();
    bgs = POP_STR();
    border = POP_L();
    tiles = POP_STR();
    c = POP_L();
    y = POP_D();
    x = POP_D();
    qs_release( bgs );
    gfx_point_arg( x, y, flags & 1, &x, &y );
    w = gfx_width_px();
    h = gfx_height_px();
    tile = NULL;
    fill = (flags & 2) && !(flags & 4) ? gfx_colour_arg( c, 1 ) : gfx_fg();
    if ( flags & 4 ) {
        int per = 1;
        tile_mode = gfx_mode() == 10 ? 4 : gfx_colors() == 256 ? 0 : gfx_colors() == 4 ? 1 : gfx_colors() == 2 ? 2 : 3;
        per = tile_mode == 3 ? 4 : tile_mode == 4 ? 2 : 1;
        if ( QS_LEN( tiles ) == 0 || QS_LEN( tiles ) > 64 ) {        /* 64 bytes in every mode, as QBasic */
            qs_release( tiles );
            vm_error( E_ILLEGAL_CALL );
        }
        tile_rows = (int)((QS_LEN( tiles ) + (unsigned int)per - 1) / (unsigned int)per);
        tile = (uint8_t *)try_alloc( (unsigned int)(tile_rows * per) );
        if ( tile == NULL ) {
            qs_release( tiles );
            vm_error( E_OUT_OF_MEMORY );
        }
        mem_set( tile, 0, (unsigned int)(tile_rows * per) );
        mem_cpy( tile, tiles->text, tiles->len );
    }
    qs_release( tiles );
    stop = (flags & 8) ? gfx_colour_arg( border, 1 ) : fill;
    gfx_to_screen( x, y, &sx, &sy );
    gfx_set_last( x, y );
    gfx_view_box( &vx1, &vy1, &vx2, &vy2 );
    if ( sx < vx1 || sx > vx2 || sy < vy1 || sy > vy2 || gfx_get_px( sx, sy ) == stop ) {
        xfree( tile );
        return;
    }
    seen = (uint8_t *)try_alloc( (unsigned int)w * (unsigned int)h / 8 + 1 );
    spans = (SPAN *)try_alloc( (unsigned int)cap * sizeof( SPAN ) );
    if ( seen == NULL || spans == NULL ) {
        xfree( seen );
        xfree( spans );
        xfree( tile );
        vm_error( E_OUT_OF_MEMORY );
    }
    mem_set( seen, 0, (unsigned int)w * (unsigned int)h / 8 + 1 );
    spans[nspans].x0 = (int16_t)sx;
    spans[nspans].y = (int16_t)sy;
    nspans++;
    /* Every pixel looked at below is inside the viewport (the seed was
       held to it, a run stops at its edges, rows outside it are passed
       over), so the page is read and written directly, and each run is
       marked changed once. */
    page = gfx_active_page();
    pic = gfx_page( page );
#define SEEN( px, py )  (seen[((unsigned int)(py) * (unsigned int)w + (unsigned int)(px)) >> 3] & (1 << (((unsigned int)(py) * (unsigned int)w + (unsigned int)(px)) & 7)))
#define SETSEEN( px, py ) (seen[((unsigned int)(py) * (unsigned int)w + (unsigned int)(px)) >> 3] |= (uint8_t)(1 << (((unsigned int)(py) * (unsigned int)w + (unsigned int)(px)) & 7)))
#define PIXEL( px, py ) (pic[(unsigned int)(py) * (unsigned int)w + (unsigned int)(px)])
    while ( nspans > 0 ) {
        SPAN s = spans[--nspans];
        int left, right, px, ny, dir;
        if ( SEEN( s.x0, s.y ) || PIXEL( s.x0, s.y ) == stop ) {
            continue;
        }
        /* the whole run of this row the seed is in */
        left = s.x0;
        while ( left > vx1 && !SEEN( left - 1, s.y ) && PIXEL( left - 1, s.y ) != stop ) {
            left--;
        }
        right = s.x0;
        while ( right < vx2 && !SEEN( right + 1, s.y ) && PIXEL( right + 1, s.y ) != stop ) {
            right++;
        }
        row = pic + (unsigned int)s.y * (unsigned int)w;
        for ( px = left; px <= right; px++ ) {
            SETSEEN( px, s.y );
        }
        if ( tile == NULL ) {
            mem_set( row + left, fill, (unsigned int)(right - left + 1) );
        } else {
            for ( px = left; px <= right; px++ ) {
                row[px] = (uint8_t)tile_colour( px, s.y );
            }
        }
        gfx_changed( page, left, s.y, right, s.y );
        /* seeds in the rows above and below */
        for ( dir = -1; dir <= 1; dir += 2 ) {
            ny = s.y + dir;
            if ( ny < vy1 || ny > vy2 ) {
                continue;
            }
            px = left;
            while ( px <= right ) {
                while ( px <= right && (SEEN( px, ny ) || PIXEL( px, ny ) == stop) ) {
                    px++;
                }
                if ( px > right ) {
                    break;
                }
                if ( nspans == cap ) {
                    SPAN *grown;
                    cap *= 2;
                    grown = (SPAN *)try_realloc( spans, (unsigned int)cap * sizeof( SPAN ) );
                    if ( grown == NULL ) {
                        xfree( seen );
                        xfree( spans );
                        xfree( tile );
                        vm_error( E_OUT_OF_MEMORY );
                    }
                    spans = grown;
                }
                spans[nspans].x0 = (int16_t)px;
                spans[nspans].y = (int16_t)ny;
                nspans++;
                while ( px <= right && !SEEN( px, ny ) && PIXEL( px, ny ) != stop ) {
                    px++;
                }
            }
        }
    }
#undef SEEN
#undef SETSEEN
#undef PIXEL
    xfree( seen );
    xfree( spans );
    xfree( tile );
    tile = NULL;
}

/* ------------------------------------------------------------------ */
/* DRAW                                                                */
/* ------------------------------------------------------------------ */

STR **mem_varptr_string( const uint8_t *bytes, QTYPE *type, void **addr );

static int draw_colour;
static int draw_angle;          /* A: 0-3 */
static double draw_turn;        /* TA, degrees */
static int draw_scale = 4;

void draw_reset( void )
{
    draw_angle = 0;
    draw_turn = 0;
    draw_scale = 4;
}

static void skip_blanks( MACRO *cur )
{
    while ( cur->pos < cur->len && (cur->text[cur->pos] == ' ' || cur->text[cur->pos] == ';'
                                    || cur->text[cur->pos] == '\t') ) {
        cur->pos++;
    }
}

/* a number in a DRAW or PLAY string: digits, or = and a VARPTR$ */
int macro_number( MACRO *cur, double *val, int allow_sign )
{
    int neg = 0, any = 0;
    double v = 0;

    skip_blanks( cur );
    if ( cur->pos < cur->len && cur->text[cur->pos] == '=' ) {
        QTYPE type;
        void *addr;
        cur->pos++;
        if ( cur->pos + 3 > cur->len ) {
            vm_error( E_ILLEGAL_CALL );
        }
        mem_varptr_string( (const uint8_t *)cur->text + cur->pos, &type, &addr );
        cur->pos += 3;
        switch ( TKIND( type ) ) {
        case TY_INT:    *val = *(int16_t *)addr; break;
        case TY_LONG:   *val = *(int32_t *)addr; break;
        case TY_SINGLE: *val = *(float *)addr; break;
        case TY_DOUBLE: *val = *(double *)addr; break;
        default:        vm_error( E_ILLEGAL_CALL );
        }
        if ( cur->pos < cur->len && cur->text[cur->pos] == ';' ) {
            cur->pos++;
        }
        return 1;
    }
    if ( allow_sign && cur->pos < cur->len && (cur->text[cur->pos] == '-' || cur->text[cur->pos] == '+') ) {
        neg = cur->text[cur->pos] == '-';
        cur->pos++;
    }
    while ( cur->pos < cur->len && cur->text[cur->pos] >= '0' && cur->text[cur->pos] <= '9' ) {
        v = v * 10 + (cur->text[cur->pos] - '0');
        cur->pos++;
        any = 1;
    }
    *val = neg ? -v : v;
    return any;
}

/* a move of (dx, dy) in drawing units from the current point, turned by
   A and TA; blank: no line; back: return to where it started */
static void draw_move( double dx, double dy, int blank, int back, int relative, double ax, double ay )
{
    double lx, ly, nx, ny, rad, cs, sn, tx;
    int sx0, sy0, sx1, sy1;

    gfx_last( &lx, &ly );
    if ( relative ) {
        /* S scales to whole units, cut towards zero */
        dx = fp_trunc( dx * draw_scale / 4 );
        dy = fp_trunc( dy * draw_scale / 4 );
        rad = (draw_angle * 90 + draw_turn) * PI2 / 360;
        if ( rad != 0 ) {
            /* turned on a square grid: y is in the screen's aspect */
            double aspect = default_aspect();
            cs = fp_cos( rad );
            sn = fp_sin( rad );
            dy = dy / aspect;
            tx = dx * cs + dy * sn;
            dy = (dy * cs - dx * sn) * aspect;
            dx = tx;
        }
        nx = lx + dx;
        ny = ly + dy;
    } else {
        nx = ax;
        ny = ay;
    }
    if ( !blank ) {
        gfx_to_screen( lx, ly, &sx0, &sy0 );
        gfx_to_screen( nx, ny, &sx1, &sy1 );
        gfx_line( sx0, sy0, sx1, sy1, draw_colour );
    }
    if ( !back ) {
        gfx_set_last( fp_round( nx ), fp_round( ny ) );
    }
}

static void draw_string( const char *text, unsigned int len, int depth )
{
    MACRO cur;
    int ch, blank = 0, back = 0;
    double n, n2;

    if ( depth > 8 ) {
        vm_error( E_ILLEGAL_CALL );
    }
    cur.text = text;
    cur.len = len;
    cur.pos = 0;
    for ( ;; ) {
        skip_blanks( &cur );
        if ( cur.pos >= cur.len ) {
            break;
        }
        ch = ch_upper( cur.text[cur.pos++] );
        switch ( ch ) {
        case 'B':
            blank = 1;
            continue;
        case 'N':
            back = 1;
            continue;
        case 'U': case 'D': case 'L': case 'R':
        case 'E': case 'F': case 'G': case 'H':
            if ( !macro_number( &cur, &n, 0 ) ) {
                n = 1;
            }
            switch ( ch ) {
            case 'U': draw_move( 0, -n, blank, back, 1, 0, 0 ); break;
            case 'D': draw_move( 0, n, blank, back, 1, 0, 0 ); break;
            case 'L': draw_move( -n, 0, blank, back, 1, 0, 0 ); break;
            case 'R': draw_move( n, 0, blank, back, 1, 0, 0 ); break;
            case 'E': draw_move( n, -n, blank, back, 1, 0, 0 ); break;
            case 'F': draw_move( n, n, blank, back, 1, 0, 0 ); break;
            case 'G': draw_move( -n, n, blank, back, 1, 0, 0 ); break;
            case 'H': draw_move( -n, -n, blank, back, 1, 0, 0 ); break;
            }
            break;
        case 'M': {
            int relative;
            skip_blanks( &cur );
            relative = cur.pos < cur.len && (cur.text[cur.pos] == '+' || cur.text[cur.pos] == '-');
            if ( !macro_number( &cur, &n, 1 ) ) {
                vm_error( E_ILLEGAL_CALL );
            }
            skip_blanks( &cur );
            if ( cur.pos >= cur.len || cur.text[cur.pos] != ',' ) {
                vm_error( E_ILLEGAL_CALL );
            }
            cur.pos++;
            if ( !macro_number( &cur, &n2, 1 ) ) {
                vm_error( E_ILLEGAL_CALL );
            }
            if ( relative ) {
                draw_move( n, n2, blank, back, 1, 0, 0 );
            } else {
                draw_move( 0, 0, blank, back, 0, n, n2 );
            }
            break;
        }
        case 'A':
            if ( !macro_number( &cur, &n, 0 ) || n < 0 || n > 3 ) {
                vm_error( E_ILLEGAL_CALL );
            }
            draw_angle = (int)n;
            draw_turn = 0;
            break;
        case 'T':
            skip_blanks( &cur );
            if ( cur.pos >= cur.len || ch_upper( cur.text[cur.pos] ) != 'A' ) {
                vm_error( E_ILLEGAL_CALL );
            }
            cur.pos++;
            if ( !macro_number( &cur, &n, 1 ) || n < -360 || n > 360 ) {
                vm_error( E_ILLEGAL_CALL );
            }
            draw_turn = n;
            draw_angle = 0;
            break;
        case 'C':
            if ( !macro_number( &cur, &n, 0 ) ) {
                vm_error( E_ILLEGAL_CALL );
            }
            draw_colour = gfx_colour_arg( (int32_t)n, 1 );
            break;
        case 'S':
            if ( !macro_number( &cur, &n, 0 ) || n < 1 || n > 255 ) {
                vm_error( E_ILLEGAL_CALL );
            }
            draw_scale = (int)n;
            break;
        case 'P': {
            double lx, ly;
            if ( !macro_number( &cur, &n, 0 ) ) {
                vm_error( E_ILLEGAL_CALL );
            }
            skip_blanks( &cur );
            if ( cur.pos >= cur.len || cur.text[cur.pos] != ',' ) {
                vm_error( E_ILLEGAL_CALL );
            }
            cur.pos++;
            if ( !macro_number( &cur, &n2, 0 ) ) {
                vm_error( E_ILLEGAL_CALL );
            }
            gfx_last( &lx, &ly );
            PUSH_D( lx );
            PUSH_D( ly );
            PUSH_L( (int32_t)n );
            PUSH_STR( NULL );
            PUSH_L( (int32_t)n2 );
            PUSH_STR( NULL );
            PUSH_L( 2 | 8 );
            rtf_PAINT();
            break;
        }
        case 'X': {
            QTYPE type;
            void *addr;
            STR **slot;
            STR *sub;
            if ( cur.pos + 3 > cur.len ) {
                vm_error( E_ILLEGAL_CALL );
            }
            slot = mem_varptr_string( (const uint8_t *)cur.text + cur.pos, &type, &addr );
            cur.pos += 3;
            if ( slot == NULL ) {
                vm_error( E_ILLEGAL_CALL );
            }
            sub = qs_retain( *slot );
            PUSH_STR( sub );                    /* held on the stack: an error in it frees it */
            draw_string( QS_TEXT( sub ), QS_LEN( sub ), depth + 1 );
            qs_release( POP_STR() );
            if ( cur.pos < cur.len && cur.text[cur.pos] == ';' ) {
                cur.pos++;
            }
            break;
        }
        default:
            vm_error( E_ILLEGAL_CALL );
        }
        blank = back = 0;
    }
}

void rtf_DRAW( void )
{
    STR *s = vm.sp[-1].str;              /* left on the stack: an error frees it */

    gfx_need();
    draw_colour = gfx_fg();
    draw_string( QS_TEXT( s ), QS_LEN( s ), 0 );
    qs_release( POP_STR() );
}

/* ------------------------------------------------------------------ */
/* GET and PUT                                                         */
/* ------------------------------------------------------------------ */

/* bits a pixel, and planes */
static void layout( int *bpp, int *planes )
{
    if ( gfx_mode() == 10 ) {
        *bpp = 1;                       /* two planes, as the EGA keeps them */
        *planes = 2;
        return;
    }
    switch ( gfx_colors() ) {
    case 256:   *bpp = 8; *planes = 1; return;
    case 4:     *bpp = 2; *planes = 1; return;
    case 2:     *bpp = 1; *planes = 1; return;
    }
    *bpp = 1;
    *planes = 4;
}

/* the bytes from "elem" to the end of the array */
static unsigned int room_in( ARR *arr, uint8_t *elem )
{
    uint8_t *end = arr->data + arr->count * arr->esize;

    return elem >= arr->data && elem <= end ? (unsigned int)(end - elem) : 0;
}

/* GET (x1,y1)-(x2,y2), array(i): flags 1 STEP first, 2 STEP second */
void rtf_GGET( void )
{
    int flags = (int)POP_L();
    uint8_t *elem = (uint8_t *)POP_A();
    ARR *arr = *(ARR **)POP_A();
    double y2 = POP_D(), x2 = POP_D(), y1 = POP_D(), x1 = POP_D();
    int sx1, sy1, sx2, sy2, t, w, h, bpp, planes, rowbytes, x, y, p;
    unsigned int need;
    uint8_t *out, *pic;

    gfx_need();
    if ( arr == NULL ) {
        vm_error( E_SUBSCRIPT );
    }
    if ( TKIND( arr->type ) == TY_STR ) {
        vm_error( E_TYPE_MISMATCH );            /* its elements are string pointers */
    }
    if ( elem == NULL ) {
        elem = arr->data;
    }
    gfx_point_arg( x1, y1, flags & 1, &x1, &y1 );
    gfx_point_arg( x2, y2, flags & 2, &x2, &y2 );
    gfx_to_screen( x1, y1, &sx1, &sy1 );
    gfx_to_screen( x2, y2, &sx2, &sy2 );
    if ( sx1 > sx2 ) {
        t = sx1; sx1 = sx2; sx2 = t;
    }
    if ( sy1 > sy2 ) {
        t = sy1; sy1 = sy2; sy2 = t;
    }
    if ( sx1 < 0 || sy1 < 0 || sx2 >= gfx_width_px() || sy2 >= gfx_height_px() ) {
        vm_error( E_ILLEGAL_CALL );
    }
    w = sx2 - sx1 + 1;
    h = sy2 - sy1 + 1;
    layout( &bpp, &planes );
    rowbytes = (w * bpp + 7) / 8;
    need = 4 + (unsigned int)rowbytes * (unsigned int)planes * (unsigned int)h;
    if ( need > room_in( arr, elem ) ) {
        vm_error( E_ILLEGAL_CALL );
    }
    ((uint16_t *)elem)[0] = (uint16_t)(w * bpp);
    ((uint16_t *)elem)[1] = (uint16_t)h;
    out = elem + 4;
    pic = gfx_page( gfx_active_page() );
    for ( y = 0; y < h; y++ ) {
        const uint8_t *row = pic + (unsigned int)(sy1 + y) * (unsigned int)gfx_width_px() + (unsigned int)sx1;
        for ( p = 0; p < planes; p++ ) {
            mem_set( out, 0, (unsigned int)rowbytes );
            for ( x = 0; x < w; x++ ) {
                int c = row[x];
                if ( bpp == 8 ) {
                    out[x] = (uint8_t)c;
                } else if ( planes > 1 ) {
                    if ( (c >> p) & 1 ) {
                        out[x >> 3] |= (uint8_t)(0x80 >> (x & 7));
                    }
                } else {
                    int bit = x * bpp;
                    out[bit >> 3] |= (uint8_t)((c & ((1 << bpp) - 1)) << (8 - bpp - (bit & 7)));
                }
            }
            out += rowbytes;
        }
    }
}

/* PUT (x, y), array(i), action: 0 PSET, 1 PRESET, 2 AND, 3 OR, 4 XOR */
void rtf_GPUT( void )
{
    int flags = (int)POP_L(), action = (int)POP_L();
    uint8_t *elem = (uint8_t *)POP_A();
    ARR *arr = *(ARR **)POP_A();
    double y = POP_D(), x = POP_D();
    int sx, sy, w, h, bpp, planes, rowbytes, px, py, p, mask, c, old;
    int vx1, vy1, vx2, vy2, x_from, x_to, y_from, y_to, pw;
    const uint8_t *in;
    uint8_t *pic, *row;
    unsigned int need;

    gfx_need();
    if ( arr == NULL ) {
        vm_error( E_SUBSCRIPT );
    }
    if ( TKIND( arr->type ) == TY_STR ) {
        vm_error( E_TYPE_MISMATCH );            /* its elements are string pointers */
    }
    if ( elem == NULL ) {
        elem = arr->data;
    }
    if ( room_in( arr, elem ) < 4 ) {
        vm_error( E_ILLEGAL_CALL );
    }
    layout( &bpp, &planes );
    mask = bpp == 8 ? 255 : planes > 1 ? (1 << planes) - 1 : (1 << bpp) - 1;
    w = ((uint16_t *)elem)[0] / bpp;
    h = ((uint16_t *)elem)[1];
    rowbytes = (w * bpp + 7) / 8;
    need = 4 + (unsigned int)rowbytes * (unsigned int)planes * (unsigned int)h;
    if ( w <= 0 || h <= 0 || need > room_in( arr, elem ) ) {
        vm_error( E_ILLEGAL_CALL );
    }
    gfx_point_arg( x, y, flags & 1, &x, &y );
    gfx_to_screen( x, y, &sx, &sy );
    if ( sx < 0 || sy < 0 || sx + w > gfx_width_px() || sy + h > gfx_height_px() ) {
        vm_error( E_ILLEGAL_CALL );
    }
    /* the part inside the viewport is put, straight onto the working
       page; a pixel outside it is left as it is */
    gfx_view_box( &vx1, &vy1, &vx2, &vy2 );
    x_from = vx1 > sx ? vx1 - sx : 0;
    x_to = vx2 < sx + w - 1 ? vx2 - sx : w - 1;
    y_from = vy1 > sy ? vy1 - sy : 0;
    y_to = vy2 < sy + h - 1 ? vy2 - sy : h - 1;
    pic = gfx_page( gfx_active_page() );
    pw = gfx_width_px();
    for ( py = y_from; py <= y_to; py++ ) {
        in = elem + 4 + (unsigned int)py * (unsigned int)rowbytes * (unsigned int)planes;
        row = pic + (unsigned int)(sy + py) * (unsigned int)pw + (unsigned int)sx;
        for ( px = x_from; px <= x_to; px++ ) {
            if ( bpp == 8 ) {
                c = in[px];
            } else if ( planes > 1 ) {
                c = 0;
                for ( p = 0; p < planes; p++ ) {
                    if ( in[p * rowbytes + (px >> 3)] & (0x80 >> (px & 7)) ) {
                        c |= 1 << p;
                    }
                }
            } else {
                int bit = px * bpp;
                c = (in[bit >> 3] >> (8 - bpp - (bit & 7))) & mask;
            }
            old = row[px];
            switch ( action ) {
            case 0:                     break;
            case 1: c = ~c & mask;      break;
            case 2: c = old & c;        break;
            case 3: c = old | c;        break;
            default: c = old ^ c;       break;
            }
            row[px] = (uint8_t)c;
        }
    }
    if ( x_from <= x_to && y_from <= y_to ) {
        gfx_changed( gfx_active_page(), sx + x_from, sy + y_from, sx + x_to, sy + y_to );
    }
}
