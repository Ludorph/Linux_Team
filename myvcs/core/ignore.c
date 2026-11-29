#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "myvcs.h"

/// 기본 무시 패턴
static lss_cstr g_builtin[] =
{
	".myvcs", "*.swp", "*.swx", "*~", ".goutputstream-*", "4913", ".myvcs-tmp-*"
};

#define IGNORE_BUILTIN_COUNT	( sizeof( g_builtin ) / sizeof( g_builtin[ 0 ] ) )

struct mv_ignore
{
	lss_str*	patterns;
	lss_u32		count;
	lss_u32		cap;
};

/// 패턴 하나를 복사해서 추가한다. 성공 0, 실패 -1
static lss_i32 ignore_add( mv_ignore* ig, lss_cstr pattern )
{
	lss_str copy;

	if( ig->count == ig->cap )
	{
		lss_u32	new_cap = 0 == ig->cap ? 16 : ig->cap * 2;
		lss_str* grown = realloc( ig->patterns, sizeof( lss_str ) * new_cap );

		if( lss_null == grown )
			return -1;
		ig->patterns = grown;
		ig->cap = new_cap;
	}
	copy = strdup( pattern );
	if( lss_null == copy )
		return -1;
	ig->patterns[ ig->count++ ] = copy;
	return 0;
}

/// path 의 내용을 전부 읽어 NUL 로 끝나는 버퍼로 돌려준다. 실패하면 lss_null
static lss_str ignore_read_file( lss_cstr path )
{
	lss_i32	fd = open( path, O_RDONLY );
	lss_str	buf = lss_null;
	size_t	len = 0;
	size_t	cap = 0;

	if( -1 == fd )
		return lss_null;
	for( ;; )
	{
		ssize_t n;

		if( len + 1 >= cap )
		{
			size_t	new_cap = 0 == cap ? 1024 : cap * 2;
			lss_str grown = realloc( buf, new_cap );

			if( lss_null == grown )
			{
				free( buf );
				close( fd );
				return lss_null;
			}
			buf = grown;
			cap = new_cap;
		}
		n = read( fd, buf + len, cap - len - 1 );
		if( -1 == n )
		{
			if( EINTR == errno )
				continue;
			free( buf );
			close( fd );
			return lss_null;
		}
		if( 0 == n )
			break;
		len += (size_t)n;
	}
	close( fd );
	if( lss_null == buf )
		return lss_null;
	buf[ len ] = '\0';
	return buf;
}

/// 사용자 파일 내용에서 줄 단위로 패턴을 추가한다. 빈 줄과 # 줄은 건너뛴다
static lss_i32 ignore_parse( mv_ignore* ig, lss_str text )
{
	lss_str	save = lss_null;
	lss_str	line;

	for( line = strtok_r( text, "\n", &save ); lss_null != line; line = strtok_r( lss_null, "\n", &save ) )
	{
		size_t len = strlen( line );

		while( 0 < len && '\r' == line[ len - 1 ] )
			line[ --len ] = '\0';
		if( 0 == len || '#' == line[ 0 ] )
			continue;
		if( -1 == ignore_add( ig, line ) )
			return -1;
	}
	return 0;
}

mv_ignore* ignore_new( lss_cstr root )
{
	mv_ignore*	ig = lss_null;
	lss_str		path = lss_null;
	lss_str		text = lss_null;
	size_t		i;

	do
	{
		if( lss_null == root )
		{
			errno = EINVAL;
			break;
		}
		ig = calloc( 1, sizeof( *ig ) );
		if( lss_null == ig )
			break;
		for( i = 0; i < IGNORE_BUILTIN_COUNT; i++ )
		{
			if( -1 == ignore_add( ig, g_builtin[ i ] ) )
			{
				ignore_free( ig );
				return lss_null;
			}
		}
		path = malloc( strlen( root ) + 1 + strlen( ".myvcsignore" ) + 1 );
		if( lss_null == path )
		{
			ignore_free( ig );
			return lss_null;
		}
		strcpy( path, root );
		strcat( path, "/.myvcsignore" );
		text = ignore_read_file( path );		/// 없으면 기본 패턴만 쓴다
		free( path );
		if( lss_null != text )
		{
			lss_i32 ret = ignore_parse( ig, text );

			free( text );
			if( -1 == ret )
			{
				ignore_free( ig );
				return lss_null;
			}
		}
		return ig;
	} while( lss_false );

	free( ig );
	return lss_null;
}

lss_bool ignore_match( const mv_ignore* ig, lss_cstr rel_path )
{
	lss_u32	i;

	if( lss_null == ig || lss_null == rel_path )
		return lss_false;
	for( i = 0; i < ig->count; i++ )
	{
		lss_cstr	pat = ig->patterns[ i ];
		lss_cstr	p = rel_path;

		if( 0 == fnmatch( pat, rel_path, 0 ) )
			return lss_true;
		/// 경로 요소 하나씩 비교
		while( '\0' != *p )
		{
			lss_cstr	slash = strchr( p, '/' );
			size_t		len = lss_null == slash ? strlen( p ) : (size_t)( slash - p );

			if( 0 < len )
			{
				char	comp[ 4096 ];

				if( len < sizeof( comp ) )
				{
					memcpy( comp, p, len );
					comp[ len ] = '\0';
					if( 0 == fnmatch( pat, comp, 0 ) )
						return lss_true;
				}
			}
			if( lss_null == slash )
				break;
			p = slash + 1;
		}
	}
	return lss_false;
}

void ignore_free( mv_ignore* ig )
{
	lss_u32	i;

	if( lss_null == ig )
		return;
	for( i = 0; i < ig->count; i++ )
		free( ig->patterns[ i ] );
	free( ig->patterns );
	free( ig );
}
