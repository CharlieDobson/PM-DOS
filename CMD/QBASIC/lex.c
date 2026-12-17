/*
 * LEX.C - a line of a program into tokens.
 *
 * A token keeps where it came from (column and length), not a copy of
 * the text: the listing and the error messages both point back into the
 * line.  A name keeps its dots - "a.b" may be a record and its field or
 * one name, and only the compiler knows which - and its suffix is noted
 * apart from it.  What the lexer cannot know (a sign or a subtraction,
 * LINE's "-(") COMP.C marks on the tokens while it reads them - LIST.C's
 * list_mark does, for a line loaded from a file - and LIST.C goes by
 * the marks.
 */
#include "qb.h"

/* two of the lexer's messages, which the compiler and the editor give too */
const char lex_too_long[] = "Line too long";
const char lex_bad_lineno[] = "Invalid line number";

static const char *const kw_text[KW_COUNT] = {
#define KW( id, text ) text,
#include "kw.h"
#undef KW
};

const char *kw_name( int kw )
{
    return kw >= 0 && kw < KW_COUNT ? kw_text[kw] : "";
}

/* the reserved word spelled name[0..len), in either case, or -1 */
int kw_lookup( const char *name, unsigned int len )
{
    char upper[NAME_MAX + 2];
    int lo = 0, hi = KW_COUNT - 1, mid, cmp;
    unsigned int i;

    if ( len == 0 || len > NAME_MAX + 1 ) {
        return -1;
    }
    for ( i = 0; i < len; i++ ) {
        upper[i] = (char)ch_upper( name[i] );
    }
    upper[len] = 0;
    while ( lo <= hi ) {
        mid = (lo + hi) / 2;
        cmp = str_cmp( upper, kw_text[mid] );
        if ( cmp == 0 ) {
            return mid;
        }
        if ( cmp < 0 ) {
            hi = mid - 1;
        } else {
            lo = mid + 1;
        }
    }
    return -1;
}

int lex_suffix_type( int ch )
{
    switch ( ch ) {
    case '%':   return TY_INT;
    case '&':   return TY_LONG;
    case '!':   return TY_SINGLE;
    case '#':   return TY_DOUBLE;
    case '$':   return TY_STR;
    }
    return TY_NONE;
}

static int is_alpha( int ch )
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

static int is_digit( int ch )
{
    return ch >= '0' && ch <= '9';
}

static int is_namech( int ch )
{
    return is_alpha( ch ) || is_digit( ch ) || ch == '.';
}

static int is_space( int ch )
{
    return ch == ' ' || ch == '\t';
}

/* the end of a number written in decimal, from "pos": digits, a point,
   digits, an exponent if the E or D has digits (or a sign) after it,
   and a suffix */
static unsigned int number_end( const char *text, unsigned int len, unsigned int pos )
{
    unsigned int save;

    while ( pos < len && is_digit( text[pos] ) ) {
        pos++;
    }
    if ( pos < len && text[pos] == '.' ) {
        pos++;
        while ( pos < len && is_digit( text[pos] ) ) {
            pos++;
        }
    }
    if ( pos < len && (ch_upper( text[pos] ) == 'E' || ch_upper( text[pos] ) == 'D') ) {
        save = pos;
        pos++;
        if ( pos < len && (text[pos] == '+' || text[pos] == '-') ) {
            pos++;
        }
        if ( pos < len && is_digit( text[pos] ) ) {
            while ( pos < len && is_digit( text[pos] ) ) {
                pos++;
            }
        } else {
            pos = save;             /* an E with no digits is not an exponent */
        }
    }
    if ( pos < len && (text[pos] == '%' || text[pos] == '&' || text[pos] == '!' || text[pos] == '#') ) {
        pos++;
    }
    return pos;
}

static unsigned int radix_end( const char *text, unsigned int len, unsigned int pos )
{
    int hex = 0;

    pos++;                                      /* the & */
    if ( pos < len && ch_upper( text[pos] ) == 'H' ) {
        hex = 1;
        pos++;
    } else if ( pos < len && ch_upper( text[pos] ) == 'O' ) {
        pos++;
    }
    while ( pos < len ) {
        int ch = ch_upper( text[pos] );
        if ( is_digit( ch ) && (hex || ch <= '7') ) {
            pos++;
        } else if ( hex && ch >= 'A' && ch <= 'F' ) {
            pos++;
        } else {
            break;
        }
    }
    if ( pos < len && (text[pos] == '%' || text[pos] == '&') ) {
        pos++;
    }
    return pos;
}

/* the end of a run of name characters from "pos" (a letter there) */
static unsigned int name_end( const char *text, unsigned int len, unsigned int pos )
{
    while ( pos < len && is_namech( text[pos] ) ) {
        pos++;
    }
    return pos;
}

/* the word at text[start..end) as lex_line takes it: a keyword (one with
   a $ in its spelling takes the $ after it), or -1 for a name */
static int word_kw( const char *text, unsigned int len, unsigned int start, unsigned int end )
{
    if ( end < len && text[end] == '$' ) {
        return kw_lookup( text + start, end + 1 - start );     /* LEFT$; LEN$ is a name */
    }
    return kw_lookup( text + start, end - start );
}

/* is text[0..len) the word "upper", in either case? */
static int is_word( const char *text, unsigned int len, const char *upper )
{
    unsigned int i;

    for ( i = 0; i < len; i++ ) {
        if ( upper[i] == 0 || ch_upper( text[i] ) != upper[i] ) {
            return 0;
        }
    }
    return upper[len] == 0;
}

/* The end of the number written at text[pos..), if lex_line surely
   takes it: no exponent, no % or & (they have ranges), 30 digits or
   fewer.  0: not sure. */
static unsigned int sure_number( const char *text, unsigned int len, unsigned int pos )
{
    unsigned int digits = 0;

    while ( pos < len && is_digit( text[pos] ) ) {
        pos++;
        digits++;
    }
    if ( pos < len && text[pos] == '.' ) {
        pos++;
        while ( pos < len && is_digit( text[pos] ) ) {
            pos++;
            digits++;
        }
    }
    if ( digits > 30 ) {
        return 0;
    }
    if ( pos < len ) {
        switch ( ch_upper( text[pos] ) ) {
        case 'E':
        case 'D':
        case '%':
        case '&':
            return 0;
        case '!':
        case '#':
            pos++;
            break;
        }
    }
    return pos;
}

/* The keyword a line's first statement starts with (after a line number
   and a label), or -1, without the tokens: for the compiler's readings
   of the lines around the one it compiles or checks, which act only on
   lines that start with certain keywords.  It is the keyword lex_line
   gives, whenever lex_line takes the line.  *sure: 1 if lex_line takes
   the line for certain; 0 if it may refuse it (an Overflow, a name too
   long, a line number too high - the caller lexes such a line to see).
   A token takes a byte or more, so 1,020 bytes cannot make too many. */
int lex_first_kw( const char *text, unsigned int len, int *sure )
{
    unsigned int pos = 0, start, end, look;
    int first = 1, label_ok = 1, found = 0, kw = -1, word, quoted;
    long number;

    *sure = len <= 1020;
    for ( ;; ) {
        while ( pos < len && is_space( text[pos] ) ) {
            pos++;
        }
        if ( pos >= len ) {
            return kw;
        }
        start = pos;
        if ( first && is_digit( text[pos] ) ) {
            for ( number = 0; pos < len && is_digit( text[pos] ); pos++ ) {
                if ( number <= 65529L ) {
                    number = number * 10 + (text[pos] - '0');
                }
            }
            if ( number > 65529L ) {
                *sure = 0;                      /* Invalid line number */
                return -1;
            }
            first = 0;
            continue;                           /* (a label may follow) */
        }
        first = 0;
        if ( is_alpha( text[pos] ) ) {
            end = name_end( text, len, pos );
            if ( end - start > NAME_MAX ) {
                *sure = 0;                      /* Identifier too long */
                return kw;
            }
            pos = end;
            /* after the first word only REM, DATA and a keyword before
               an & change how the rest is read */
            if ( !found ) {
                word = word_kw( text, len, start, end );
            } else if ( pos < len && text[pos] == '$' ) {
                word = -1;                      /* (a keyword takes its $ as a name does) */
            } else if ( is_word( text + start, end - start, "REM" ) ) {
                word = KW_REM;
            } else if ( is_word( text + start, end - start, "DATA" ) ) {
                word = KW_DATA;
            } else if ( pos < len && text[pos] == '&' ) {
                word = kw_lookup( text + start, end - start );
            } else {
                word = -1;
            }
            if ( word == KW_REM ) {
                return kw;                      /* the rest is a remark */
            }
            if ( word >= 0 && pos < len && text[pos] == '$' ) {
                pos++;                          /* LEFT$ and the like */
            }
            if ( word == KW_DATA ) {
                /* the data runs to a colon outside quotes */
                for ( quoted = 0; pos < len && (quoted || text[pos] != ':'); pos++ ) {
                    if ( text[pos] == '"' ) {
                        quoted = !quoted;
                    }
                }
            } else if ( word >= 0 ) {
                if ( pos < len && text[pos] == '&' ) {
                    *sure = 0;                  /* an & after a keyword starts a number */
                    return found ? kw : word;
                }
            } else if ( pos < len && lex_suffix_type( text[pos] ) != TY_NONE ) {
                pos++;                          /* a name's suffix */
            } else if ( label_ok ) {
                for ( look = pos; look < len && is_space( text[look] ); look++ ) {
                }
                if ( look < len && text[look] == ':' ) {
                    pos = look + 1;             /* a label: the statement follows */
                    label_ok = 0;
                    continue;
                }
            }
            label_ok = 0;
            if ( !found ) {
                found = 1;
                kw = word;
            }
            continue;
        }
        label_ok = 0;
        if ( !found ) {
            found = 1;
            kw = text[pos] == '?' ? KW_PRINT : -1;
        }
        if ( is_digit( text[pos] ) || (text[pos] == '.' && pos + 1 < len && is_digit( text[pos + 1] )) ) {
            pos = sure_number( text, len, pos );
            if ( pos == 0 ) {
                *sure = 0;
                return kw;
            }
        } else if ( text[pos] == '&' ) {
            *sure = 0;                          /* &H and &O: a number that may be refused */
            return kw;
        } else if ( text[pos] == '"' ) {
            for ( pos++; pos < len && text[pos] != '"'; pos++ ) {
            }
            if ( pos < len ) {
                pos++;
            }
        } else if ( text[pos] == '\'' ) {
            return kw;                          /* the rest is a remark */
        } else {
            pos++;
        }
    }
}

int lex_line( const char *text, unsigned int len, TOKEN *toks, int max, int *err_col,
              const char **err_msg )
{
    unsigned int pos = 0, start, end, used;
    int count = 0, kw, type, first = 1, label_ok = 1, may_label, ch;
    double val;
    TOKEN *tok;

#define FAIL( col, msg )    do { *err_col = (int)(col); *err_msg = (msg); return -1; } while ( 0 )

    for ( ;; ) {
        while ( pos < len && is_space( text[pos] ) ) {
            pos++;
        }
        if ( count >= max - 1 ) {
            FAIL( pos, lex_too_long );
        }
        tok = &toks[count];
        mem_set( tok, 0, sizeof( *tok ) );
        tok->col = (uint16_t)pos;
        if ( pos >= len ) {
            tok->kind = TK_EOL;
            return count + 1;
        }
        start = pos;
        ch = (uint8_t)text[pos];
        may_label = label_ok;                   /* only the first token, or one after a line number */
        label_ok = 0;

        /* a line number, first thing on the line */
        if ( first && is_digit( ch ) ) {
            while ( pos < len && is_digit( text[pos] ) ) {
                pos++;
            }
            tok->kind = TK_LINENUM;
            tok->len = (uint16_t)(pos - start);
            tok->num = num_parse( text + start, pos - start, &used );
            if ( tok->num > 65529.0 ) {
                FAIL( start, lex_bad_lineno );
            }
            first = 0;
            label_ok = 1;                       /* "20 lbl:" - a label may follow */
            count++;
            continue;
        }

        if ( is_alpha( ch ) ) {
            pos = end = name_end( text, len, pos );
            kw = word_kw( text, len, start, end );
            if ( kw >= 0 && pos < len && text[pos] == '$' ) {
                /* a reserved word with a $ in its spelling */
                pos++;
                tok->kind = TK_KW;
                tok->kw = (uint16_t)kw;
                tok->len = (uint16_t)(pos - start);
            } else if ( kw >= 0 ) {
                /* (a reserved word with a $ that its spelling has not - LEN$,
                   PRINT$ - is a string variable, as QBasic takes it) */
                tok->kind = TK_KW;
                tok->kw = (uint16_t)kw;
                tok->len = (uint16_t)(end - start);
                if ( kw == KW_REM ) {
                    /* the rest is the remark, as it is */
                    tok->kind = TK_REM;
                    tok->len = (uint16_t)(len - start);
                    pos = len;
                } else if ( kw == KW_DATA ) {
                    count++;
                    if ( count >= max - 1 ) {
                        FAIL( pos, lex_too_long );
                    }
                    while ( pos < len && is_space( text[pos] ) ) {
                        pos++;
                    }
                    tok = &toks[count];
                    mem_set( tok, 0, sizeof( *tok ) );
                    tok->kind = TK_DATA;
                    tok->col = (uint16_t)pos;
                    start = pos;
                    {
                        int quoted = 0;
                        while ( pos < len && (quoted || text[pos] != ':') ) {
                            if ( text[pos] == '"' ) {
                                quoted = !quoted;
                            }
                            pos++;
                        }
                    }
                    end = pos;
                    while ( end > start && is_space( text[end - 1] ) ) {
                        end--;
                    }
                    tok->len = (uint16_t)(end - start);
                }
            } else {
                if ( end - start > NAME_MAX ) {
                    FAIL( start, "Identifier too long" );
                }
                tok->kind = TK_ID;
                if ( pos < len && lex_suffix_type( text[pos] ) != TY_NONE ) {
                    tok->kw = (uint16_t)(uint8_t)text[pos];
                    tok->ntype = (uint8_t)lex_suffix_type( text[pos] );
                    pos++;
                }
                tok->len = (uint16_t)(pos - start);
                if ( (end - start) >= 2 && ch_upper( text[start] ) == 'F' && ch_upper( text[start + 1] ) == 'N' ) {
                    tok->flags |= TF_FN;
                }
                /* a label: a name and a colon, first on the line */
                if ( may_label && tok->kw == 0 ) {
                    unsigned int look = pos;
                    while ( look < len && is_space( text[look] ) ) {
                        look++;
                    }
                    if ( look < len && text[look] == ':' ) {
                        tok->kind = TK_LABEL;
                        tok->len = (uint16_t)(end - start);
                        pos = look + 1;
                    }
                }
            }
            first = 0;
            count++;
            continue;
        }

        if ( is_digit( ch ) || (ch == '.' && pos + 1 < len && is_digit( text[pos + 1] )) ) {
            pos = number_end( text, len, pos );
            tok->kind = TK_NUM;
            tok->len = (uint16_t)(pos - start);
            if ( !num_scan( text + start, pos - start, &val, &type ) || DBL_BAD( val ) ) {
                FAIL( start, err_message( E_OVERFLOW ) );
            }
            if ( (type == TY_INT && (val < -32768.0 || val > 32767.0))
              || (type == TY_LONG && (val < -2147483648.0 || val > 2147483647.0))
              || (type == TY_SINGLE && (val > SNG_MAX || val < -SNG_MAX)) ) {
                FAIL( start, err_message( E_OVERFLOW ) );
            }
            tok->num = val;
            tok->ntype = (uint8_t)type;
            first = 0;
            count++;
            continue;
        }

        if ( ch == '&' ) {
            pos = radix_end( text, len, pos );
            tok->kind = TK_NUM;
            tok->len = (uint16_t)(pos - start);
            if ( !num_scan( text + start, pos - start, &val, &type ) ) {
                FAIL( start, err_message( type < 0 ? E_OVERFLOW : E_SYNTAX ) );
            }
            tok->num = val;
            tok->ntype = (uint8_t)type;
            tok->flags |= (start + 1 < len && ch_upper( text[start + 1] ) == 'H') ? TF_HEX : TF_OCT;
            first = 0;
            count++;
            continue;
        }

        first = 0;
        pos++;
        tok->len = 1;
        switch ( ch ) {
        case '"':
            while ( pos < len && text[pos] != '"' ) {
                pos++;
            }
            tok->kind = TK_STR;
            if ( pos < len ) {
                pos++;
            } else {
                tok->flags |= TF_UNTERM;
            }
            tok->len = (uint16_t)(pos - start);
            break;
        case '\'':
            tok->kind = TK_REM;
            tok->flags |= TF_APOS;
            tok->len = (uint16_t)(len - start);
            pos = len;
            break;
        case '?':
            tok->kind = TK_KW;
            tok->kw = KW_PRINT;
            tok->flags |= TF_QMARK;
            break;
        case '+':   tok->kind = TK_PLUS;    break;
        case '-':   tok->kind = TK_MINUS;   break;
        case '*':   tok->kind = TK_STAR;    break;
        case '/':   tok->kind = TK_SLASH;   break;
        case '\\':  tok->kind = TK_BSLASH;  break;
        case '^':   tok->kind = TK_CARET;   break;
        case '(':   tok->kind = TK_LPAREN;  break;
        case ')':   tok->kind = TK_RPAREN;  break;
        case ',':   tok->kind = TK_COMMA;   break;
        case ';':   tok->kind = TK_SEMI;    break;
        case ':':   tok->kind = TK_COLON;   break;
        case '#':   tok->kind = TK_HASH;    break;
        case '.':   tok->kind = TK_DOT;     break;
        case '=':
            tok->kind = TK_EQ;
            if ( pos < len && text[pos] == '<' ) {
                tok->kind = TK_LE;
                pos++;
            } else if ( pos < len && text[pos] == '>' ) {
                tok->kind = TK_GE;
                pos++;
            }
            break;
        case '<':
            tok->kind = TK_LT;
            if ( pos < len && text[pos] == '=' ) {
                tok->kind = TK_LE;
                pos++;
            } else if ( pos < len && text[pos] == '>' ) {
                tok->kind = TK_NE;
                pos++;
            }
            break;
        case '>':
            tok->kind = TK_GT;
            if ( pos < len && text[pos] == '=' ) {
                tok->kind = TK_GE;
                pos++;
            } else if ( pos < len && text[pos] == '<' ) {
                tok->kind = TK_NE;
                pos++;
            }
            break;
        default:
            tok->kind = TK_BAD;
            break;
        }
        tok->len = (uint16_t)(pos - start);
        count++;
    }
#undef FAIL
}
