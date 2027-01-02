/*
 * ATOMS.H - the names Cerulean knows by sight: HTML's elements and the
 * attributes it reads.  Each has a fixed number, A_ and the name, so
 * that code can switch on them; every other name a page uses gets the
 * next free number when it is first met (CBASE.H).
 *
 * AN ATTRIBUTE SPELLED LIKE AN ELEMENT (span, dir, link, title, style,
 * label, form) has that element's number: a name has one number.
 *
 * THE ORDER MATTERS ONLY WHERE A RANGE IS TESTED: the elements come
 * first and A_LAST_TAG marks their end.
 */
#ifndef ATOMS_H
#define ATOMS_H

/* X( name ) for a name that is a C identifier, Y( ident, "text" ) for
   one that is not */
#define ATOM_LIST( X, Y ) \
    X( html ) X( head ) X( body ) X( title ) X( base ) X( link ) X( meta ) X( style ) \
    X( script ) X( noscript ) X( template ) \
    X( a ) X( abbr ) X( address ) X( area ) X( article ) X( aside ) X( audio ) \
    X( b ) X( bdi ) X( bdo ) X( big ) X( blockquote ) X( br ) X( button ) \
    X( canvas ) X( caption ) X( center ) X( cite ) X( code ) X( col ) X( colgroup ) \
    X( data ) X( datalist ) X( dd ) X( del ) X( details ) X( dfn ) X( dialog ) X( dir ) X( div ) X( dl ) X( dt ) \
    X( em ) X( embed ) X( fieldset ) X( figcaption ) X( figure ) X( font ) X( footer ) X( form ) \
    X( frame ) X( frameset ) \
    X( h1 ) X( h2 ) X( h3 ) X( h4 ) X( h5 ) X( h6 ) X( header ) X( hgroup ) X( hr ) \
    X( i ) X( iframe ) X( img ) X( input ) X( ins ) X( kbd ) \
    X( label ) X( legend ) X( li ) X( listing ) \
    X( main ) X( map ) X( mark ) X( marquee ) X( menu ) X( meter ) \
    X( nav ) X( nobr ) X( noframes ) X( object ) X( ol ) X( optgroup ) X( option ) X( output ) \
    X( p ) X( param ) X( picture ) X( plaintext ) X( pre ) X( progress ) X( q ) \
    X( rp ) X( rt ) X( ruby ) \
    X( s ) X( samp ) X( section ) X( select ) X( small ) X( source ) X( span ) X( strike ) X( strong ) \
    X( sub ) X( summary ) X( sup ) X( svg ) \
    X( table ) X( tbody ) X( td ) X( textarea ) X( tfoot ) X( th ) X( thead ) X( time ) X( tr ) X( track ) \
    X( tt ) X( u ) X( ul ) X( var ) X( video ) X( wbr ) X( xmp ) \
    X( path ) X( g ) X( circle ) X( rect ) X( desc ) X( defs ) X( math ) \
    Y( LAST_TAG, "#tags" ) \
    X( abbrev ) X( accept ) X( action ) X( align ) X( alink ) X( alt ) X( background ) X( bgcolor ) \
    X( border ) X( cellpadding ) X( cellspacing ) X( charset ) X( checked ) X( class ) X( clear ) \
    X( color ) X( cols ) X( colspan ) X( content ) X( coords ) X( disabled ) X( enctype ) X( face ) \
    Y( for_attr, "for" ) X( height ) X( hidden ) X( href ) X( hspace ) X( id ) X( lang ) X( maxlength ) \
    X( media ) X( method ) X( multiple ) X( name ) X( nowrap ) X( open ) X( placeholder ) \
    X( readonly ) X( rel ) X( rows ) X( rowspan ) X( selected ) X( shape ) X( size ) \
    X( src ) X( srcset ) X( start ) X( target ) X( text ) X( type ) X( usemap ) X( valign ) \
    X( value ) X( vlink ) X( vspace ) X( width ) X( wrap ) X( role ) X( d ) \
    X( fill ) X( stroke ) X( cx ) X( cy ) X( r ) X( x ) X( y ) X( required ) \
    X( autofocus ) X( tabindex ) X( download ) X( datetime ) X( scope ) X( headers ) X( noshade ) \
    X( compact ) X( bordercolor ) X( marginwidth ) X( marginheight ) X( topmargin ) \
    X( leftmargin ) X( frameborder ) X( scrolling ) X( loading ) X( sizes ) X( integrity ) \
    Y( http_equiv, "http-equiv" ) Y( accept_charset, "accept-charset" ) \
    Y( aria_label, "aria-label" ) Y( aria_hidden, "aria-hidden" ) Y( stroke_width, "stroke-width" ) \
    Y( viewbox, "viewbox" ) X( formaction ) X( formmethod )

enum {
    A_NONE,
#define ATOM_X( name )          A_##name,
#define ATOM_Y( name, text )    A_##name,
    ATOM_LIST( ATOM_X, ATOM_Y )
#undef ATOM_X
#undef ATOM_Y
    A_PREDEFINED
};

#endif
