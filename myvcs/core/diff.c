#include <stdlib.h>
#include <string.h>
#include <errno.h>

#include "myvcs.h"

#define DIFF_BINARY_SCAN	8000			/// 앞 8000바이트 안에 \0 이 있으면 바이너리
#define DIFF_MAX_CELLS		4000000ULL		/// n*m 이 이 값을 넘으면 LCS 를 건너뛴다
#define DIFF_MAX_LEN		0x7FFFFFFFULL	/// 줄 수를 lss_u32 로 다루기 위한 입력 크기 한도

typedef struct diff_span
{
	lss_cstr	text;
	lss_u32		len;
} diff_span;

lss_bool diff_is_binary( lss_cstr buf, lss_u64 len )
{
	lss_u64 n = len < DIFF_BINARY_SCAN ? len : DIFF_BINARY_SCAN;

	if( lss_null == buf || 0 == n )
		return lss_false;
	return lss_null != memchr( buf, '\0', (size_t)n ) ? lss_true : lss_false;
}

/// 버퍼를 줄로 나눈다. 줄 끝 \n 은 제외하고, 마지막 줄에 \n 이 없어도 한 줄로 센다
static lss_i32 diff_split( lss_cstr buf, lss_u64 len, diff_span** out, lss_u32* count )
{
	lss_u32		n = 0;
	lss_u32		i = 0;
	lss_cstr	p = buf;
	lss_cstr	end = buf + len;
	diff_span*	spans;

	*out = lss_null;
	*count = 0;
	if( 0 == len )
		return 0;

	while( p < end )
	{
		lss_cstr nl = memchr( p, '\n', (size_t)( end - p ) );

		n++;
		p = lss_null == nl ? end : nl + 1;
	}

	spans = malloc( (size_t)n * sizeof( diff_span ) );
	if( lss_null == spans )
	{
		errno = ENOMEM;
		return -1;
	}

	p = buf;
	while( p < end )
	{
		lss_cstr nl = memchr( p, '\n', (size_t)( end - p ) );
		lss_cstr stop = lss_null == nl ? end : nl;

		spans[ i ].text = p;
		spans[ i ].len = (lss_u32)( stop - p );
		i++;
		p = lss_null == nl ? end : nl + 1;
	}
	*out = spans;
	*count = n;
	return 0;
}

static lss_bool diff_span_eq( const diff_span* x, const diff_span* y )
{
	return x->len == y->len && 0 == memcmp( x->text, y->text, x->len ) ? lss_true : lss_false;
}

static void diff_emit( mv_diff* out, lss_i8 op, const diff_span* s )
{
	out->lines[ out->count ].op = op;
	out->lines[ out->count ].text = s->text;
	out->lines[ out->count ].len = s->len;
	out->count++;
}

lss_i32 diff_buffers( lss_cstr a, lss_u64 alen, lss_cstr b, lss_u64 blen, mv_diff* out )
{
	diff_span*	sa = lss_null;
	diff_span*	sb = lss_null;
	lss_u32*	tbl = lss_null;
	lss_u32		na = 0, nb = 0;
	lss_u32		pre = 0, suf = 0;
	lss_u32		n, m, i, j;
	lss_u32		w;

	do
	{
		if( lss_null == out )
			break;
		if( ( lss_null == a && 0 != alen ) || ( lss_null == b && 0 != blen ) )
			break;
		if( DIFF_MAX_LEN < alen || DIFF_MAX_LEN < blen )
			break;
		goto args_ok;
	} while( lss_false );
	errno = EINVAL;
	return -1;

args_ok:
	out->lines = lss_null;
	out->count = 0;
	out->binary = lss_false;

	if( lss_true == diff_is_binary( a, alen ) || lss_true == diff_is_binary( b, blen ) )
	{
		out->binary = lss_true;
		return 0;
	}

	if( -1 == diff_split( a, alen, &sa, &na ) )
		return -1;
	if( -1 == diff_split( b, blen, &sb, &nb ) )
	{
		free( sa );
		return -1;
	}

	/// 앞뒤 공통 줄
	while( pre < na && pre < nb && lss_true == diff_span_eq( &sa[ pre ], &sb[ pre ] ) )
		pre++;
	while( suf < na - pre && suf < nb - pre
		&& lss_true == diff_span_eq( &sa[ na - 1 - suf ], &sb[ nb - 1 - suf ] ) )
		suf++;

	n = na - pre - suf;
	m = nb - pre - suf;

	/// 출력 줄 수는 최대 pre + suf + n + m (= na + nb - pre - suf)
	if( na + nb - pre - suf > 0 )
	{
		out->lines = malloc( (size_t)( (lss_u64)na + nb - pre - suf ) * sizeof( mv_diff_line ) );
		if( lss_null == out->lines )
		{
			free( sa );
			free( sb );
			errno = ENOMEM;
			return -1;
		}
	}

	if( DIFF_MAX_CELLS < (lss_u64)n * m )
	{
		/// 너무 커서 LCS 를 건너뛴다. 전부 삭제 + 전부 추가
		for( i = 0; i < pre; i++ )
			diff_emit( out, ' ', &sa[ i ] );
		for( i = 0; i < n; i++ )
			diff_emit( out, '-', &sa[ pre + i ] );
		for( j = 0; j < m; j++ )
			diff_emit( out, '+', &sb[ pre + j ] );
		for( i = 0; i < suf; i++ )
			diff_emit( out, ' ', &sa[ pre + n + i ] );
		free( sa );
		free( sb );
		return 0;
	}

	/// tbl[ i * w + j ] = a 중간 구간 [i..) 와 b 중간 구간 [j..) 의 LCS 길이
	w = m + 1;
	tbl = calloc( (size_t)( n + 1 ) * w, sizeof( lss_u32 ) );
	if( lss_null == tbl )
	{
		free( out->lines );
		out->lines = lss_null;
		free( sa );
		free( sb );
		errno = ENOMEM;
		return -1;
	}

	for( i = n; 0 < i; i-- )
	{
		for( j = m; 0 < j; j-- )
		{
			if( lss_true == diff_span_eq( &sa[ pre + i - 1 ], &sb[ pre + j - 1 ] ) )
				tbl[ ( i - 1 ) * w + ( j - 1 ) ] = tbl[ i * w + j ] + 1;
			else
			{
				lss_u32 down = tbl[ i * w + ( j - 1 ) ];
				lss_u32 right = tbl[ ( i - 1 ) * w + j ];

				tbl[ ( i - 1 ) * w + ( j - 1 ) ] = down < right ? right : down;
			}
		}
	}

	for( i = 0; i < pre; i++ )
		diff_emit( out, ' ', &sa[ i ] );

	i = 0;
	j = 0;
	while( i < n && j < m )
	{
		if( lss_true == diff_span_eq( &sa[ pre + i ], &sb[ pre + j ] ) )
		{
			diff_emit( out, ' ', &sa[ pre + i ] );
			i++;
			j++;
		}
		else if( tbl[ ( i + 1 ) * w + j ] >= tbl[ i * w + ( j + 1 ) ] )
		{
			diff_emit( out, '-', &sa[ pre + i ] );		/// 삭제를 추가보다 먼저
			i++;
		}
		else
		{
			diff_emit( out, '+', &sb[ pre + j ] );
			j++;
		}
	}
	for( ; i < n; i++ )
		diff_emit( out, '-', &sa[ pre + i ] );
	for( ; j < m; j++ )
		diff_emit( out, '+', &sb[ pre + j ] );

	for( i = 0; i < suf; i++ )
		diff_emit( out, ' ', &sa[ pre + n + i ] );

	free( tbl );
	free( sa );
	free( sb );
	return 0;
}

void diff_free( mv_diff* d )
{
	if( lss_null == d )
		return;
	free( d->lines );
	d->lines = lss_null;
	d->count = 0;
	d->binary = lss_false;
}
