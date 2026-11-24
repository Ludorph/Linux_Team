#include <stdlib.h>
#include <string.h>

#include "t.h"

/// "op+text\n" 을 이어붙인 문자열. 호출자가 free
static lss_str render( const mv_diff* d )
{
	size_t	total = 1;
	size_t	pos = 0;
	lss_u32	i;
	lss_str	buf;

	for( i = 0; i < d->count; i++ )
		total += 2 + d->lines[ i ].len;
	buf = malloc( total );
	if( lss_null == buf )
		return lss_null;
	for( i = 0; i < d->count; i++ )
	{
		buf[ pos++ ] = d->lines[ i ].op;
		memcpy( buf + pos, d->lines[ i ].text, d->lines[ i ].len );
		pos += d->lines[ i ].len;
		buf[ pos++ ] = '\n';
	}
	buf[ pos ] = '\0';
	return buf;
}

static void test_diff_basic( void )
{
	mv_diff		d;
	lss_cstr	a = "a\nb\nc\n";
	lss_cstr	b = "a\nB\nc\nd\n";
	lss_str		s;

	T_ASSERT( 0 == diff_buffers( a, strlen( a ), b, strlen( b ), &d ) );
	s = render( &d );
	T_ASSERT( lss_null != s );
	T_ASSERT_STR( " a\n-b\n+B\n c\n+d\n", s );
	free( s );
	diff_free( &d );
}

static void test_diff_no_trailing_newline( void )
{
	mv_diff		d;
	lss_cstr	a = "x\ny";
	lss_cstr	b = "x\ny\n";
	lss_str		s;

	T_ASSERT( 0 == diff_buffers( a, strlen( a ), b, strlen( b ), &d ) );
	s = render( &d );
	T_ASSERT( lss_null != s );
	T_ASSERT_STR( " x\n y\n", s );
	free( s );
	diff_free( &d );
}

static void test_diff_empty_sides( void )
{
	mv_diff		d;
	lss_cstr	b = "1\n2\n";
	lss_str		s;

	T_ASSERT( 0 == diff_buffers( "", 0, b, strlen( b ), &d ) );
	s = render( &d );
	T_ASSERT( lss_null != s );
	T_ASSERT_STR( "+1\n+2\n", s );
	free( s );
	diff_free( &d );

	T_ASSERT( 0 == diff_buffers( b, strlen( b ), "", 0, &d ) );
	s = render( &d );
	T_ASSERT( lss_null != s );
	T_ASSERT_STR( "-1\n-2\n", s );
	free( s );
	diff_free( &d );
}

static void test_diff_binary( void )
{
	mv_diff	d;
	char	bin[ 4 ] = { 'P', 0, 'K', 3 };

	T_ASSERT( 0 == diff_buffers( "text\n", 5, bin, 4, &d ) );
	T_ASSERT( lss_true == d.binary && 0 == d.count && lss_null == d.lines );
	diff_free( &d );
}

void suite_diff( void )
{
	T_RUN( test_diff_basic );
	T_RUN( test_diff_no_trailing_newline );
	T_RUN( test_diff_empty_sides );
	T_RUN( test_diff_binary );
}
