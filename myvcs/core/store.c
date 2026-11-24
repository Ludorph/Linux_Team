#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "repo_internal.h"

#define STORE_CHUNK		4096		/// 해시와 복사에 쓰는 read() 단위 (페이지 크기)
#define STORE_TMP_NAME	".myvcs-tmp-XXXXXX"

/// 해시 문자열이 소문자 16진수 40자인지 검사한다 (경로 조작 방지)
static lss_bool store_hex_valid( lss_cstr hex )
{
	lss_u32 i;

	if( lss_null == hex || MV_HASH_LEN != strlen( hex ) )
		return lss_false;
	for( i = 0; i < MV_HASH_LEN; i++ )
	{
		char c = hex[ i ];

		if( !( ( '0' <= c && '9' >= c ) || ( 'a' <= c && 'f' >= c ) ) )
			return lss_false;
	}
	return lss_true;
}

/// EINTR 를 다시 시도하며 len 바이트를 전부 쓴다. 성공 0, 실패 -1
static lss_i32 store_write_all( lss_i32 fd, const char* buf, size_t len )
{
	size_t off = 0;

	while( off < len )
	{
		ssize_t n = write( fd, buf + off, len - off );

		if( 0 > n )
		{
			if( EINTR == errno )
				continue;
			return -1;
		}
		off += (size_t)n;
	}
	return 0;
}

/// EINTR 를 다시 시도하며 read 한다. 읽은 바이트 수, 실패 -1
static ssize_t store_read_some( lss_i32 fd, char* buf, size_t size )
{
	for( ;; )
	{
		ssize_t n = read( fd, buf, size );

		if( 0 > n && EINTR == errno )
			continue;
		return n;
	}
}

/// in 을 EOF 까지 한 번만 읽으며 cs 에 먹인다. out 이 0 이상이면 같은 바이트를 out 에도 쓴다.
/// 성공 0, 실패 -1 (errno 유지)
static lss_i32 store_stream( lss_i32 in, lss_i32 out, GChecksum* cs )
{
	char	buf[ STORE_CHUNK ];
	ssize_t	got;

	while( 0 < ( got = store_read_some( in, buf, sizeof buf ) ) )
	{
		g_checksum_update( cs, (const guchar*)buf, (gssize)got );
		if( 0 <= out && -1 == store_write_all( out, buf, (size_t)got ) )
			return -1;
	}
	return 0 > got ? -1 : 0;
}

/// hex 에 해당하는 객체 경로(out)와 그 디렉토리(dir_out)를 만든다
static lss_i32 store_obj_path( const myvcs_repo* repo, lss_cstr hex, lss_str out, size_t size, lss_str dir_out, size_t dir_size )
{
	int n;

	if( lss_false == store_hex_valid( hex ) )
	{
		errno = EINVAL;
		return -1;
	}
	n = snprintf( dir_out, dir_size, "%s/objects/%.2s", repo->dot_dir, hex );
	if( 0 > n || (size_t)n >= dir_size )
	{
		errno = ENAMETOOLONG;
		return -1;
	}
	n = snprintf( out, size, "%s/%s", dir_out, hex + 2 );
	if( 0 > n || (size_t)n >= size )
	{
		errno = ENAMETOOLONG;
		return -1;
	}
	return 0;
}

/// mkdir -p. 이미 있는 디렉토리는 넘어간다. 성공 0, 실패 -1
static lss_i32 store_mkdirp( lss_cstr path )
{
	char	buf[ PATH_MAX ];
	size_t	len = strlen( path );
	size_t	i;

	if( len >= sizeof buf )
	{
		errno = ENAMETOOLONG;
		return -1;
	}
	memcpy( buf, path, len + 1 );
	for( i = 1; i < len; i++ )
	{
		if( '/' != buf[ i ] )
			continue;
		buf[ i ] = '\0';
		if( -1 == mkdir( buf, 0755 ) && EEXIST != errno )
			return -1;
		buf[ i ] = '/';
	}
	if( -1 == mkdir( buf, 0755 ) && EEXIST != errno )
		return -1;
	return 0;
}

/// src 내용을 dir 안의 임시 파일에 복사하고 dest 로 rename 한다 (원자적 교체).
/// 실패하면 임시 파일을 지우고 errno 를 유지한다. 성공 0, 실패 -1
static lss_i32 store_copy_atomic( lss_cstr src, lss_cstr dir, lss_cstr dest )
{
	char		tmp[ PATH_MAX ];
	char		buf[ STORE_CHUNK ];
	lss_i32		in;
	lss_i32		out;
	lss_i32		saved;
	lss_bool	ok = lss_false;
	int			n;

	n = snprintf( tmp, sizeof tmp, "%s/%s", dir, STORE_TMP_NAME );
	if( 0 > n || (size_t)n >= sizeof tmp )
	{
		errno = ENAMETOOLONG;
		return -1;
	}
	in = open( src, O_RDONLY | O_CLOEXEC );
	if( -1 == in )
		return -1;
	out = mkstemp( tmp );
	if( -1 == out )
	{
		saved = errno;
		close( in );
		errno = saved;
		return -1;
	}

	do
	{
		ssize_t got;

		while( 0 < ( got = store_read_some( in, buf, sizeof buf ) ) )
		{
			if( -1 == store_write_all( out, buf, (size_t)got ) )
				break;
		}
		if( 0 != got )
			break;							/// 읽기나 쓰기 실패 (errno 유지)
		if( -1 == fchmod( out, 0644 ) )
			break;
		ok = lss_true;
	} while( lss_false );

	saved = errno;
	close( in );
	if( -1 == close( out ) && lss_true == ok )
	{
		saved = errno;
		ok = lss_false;
	}
	if( lss_true == ok && -1 == rename( tmp, dest ) )
	{
		saved = errno;
		ok = lss_false;
	}
	if( lss_false == ok )
	{
		unlink( tmp );
		errno = saved;
		return -1;
	}
	return 0;
}

lss_i32 store_hash_file( lss_cstr abs_path, lss_str out_hex )
{
	GChecksum*	cs;
	lss_i32		fd;
	lss_i32		saved;
	lss_i32		ret;

	do
	{
		if( lss_null != abs_path && lss_null != out_hex )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	fd = open( abs_path, O_RDONLY | O_CLOEXEC );
	if( -1 == fd )
		return -1;
	cs = g_checksum_new( G_CHECKSUM_SHA1 );
	if( lss_null == cs )
	{
		close( fd );
		errno = ENOMEM;
		return -1;
	}
	ret = store_stream( fd, -1, cs );
	saved = errno;
	close( fd );
	if( 0 == ret )
	{
		memcpy( out_hex, g_checksum_get_string( cs ), MV_HASH_LEN );
		out_hex[ MV_HASH_LEN ] = '\0';
	}
	g_checksum_free( cs );
	errno = saved;
	return ret;
}

lss_i32 store_put( myvcs_repo* repo, lss_cstr abs_path, lss_str out_hex )
{
	char		tmp[ PATH_MAX ];
	char		obj[ PATH_MAX ];
	char		dir[ PATH_MAX ];
	GChecksum*	cs;
	lss_i32		in;
	lss_i32		out;
	lss_i32		saved;
	lss_bool	ok = lss_false;
	lss_bool	exists = lss_false;
	int			n;

	do
	{
		if( lss_null != repo && lss_null != abs_path && lss_null != out_hex )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	n = snprintf( tmp, sizeof tmp, "%s/objects/%s", repo->dot_dir, STORE_TMP_NAME );
	if( 0 > n || (size_t)n >= sizeof tmp )
	{
		errno = ENAMETOOLONG;
		return -1;
	}
	in = open( abs_path, O_RDONLY | O_CLOEXEC );
	if( -1 == in )
		return -1;
	cs = g_checksum_new( G_CHECKSUM_SHA1 );
	if( lss_null == cs )
	{
		close( in );
		errno = ENOMEM;
		return -1;
	}
	out = mkstemp( tmp );
	if( -1 == out )
	{
		saved = errno;
		g_checksum_free( cs );
		close( in );
		errno = saved;
		return -1;
	}

	do
	{
		/// 원본은 한 번만 읽는다: 같은 바이트가 해시와 임시 파일로 간다
		if( -1 == store_stream( in, out, cs ) )
			break;
		if( -1 == fchmod( out, 0644 ) )
			break;
		memcpy( out_hex, g_checksum_get_string( cs ), MV_HASH_LEN );
		out_hex[ MV_HASH_LEN ] = '\0';
		ok = lss_true;
	} while( lss_false );

	saved = errno;
	g_checksum_free( cs );
	close( in );
	if( -1 == close( out ) && lss_true == ok )
	{
		saved = errno;
		ok = lss_false;
	}
	if( lss_true == ok )
	{
		if( -1 == store_obj_path( repo, out_hex, obj, sizeof obj, dir, sizeof dir ) )
		{
			saved = errno;
			ok = lss_false;
		}
		else if( 0 == access( obj, F_OK ) )
			exists = lss_true;				/// 같은 내용이 이미 있다
		else if( -1 == mkdir( dir, 0755 ) && EEXIST != errno )
		{
			saved = errno;
			ok = lss_false;
		}
		else if( -1 == rename( tmp, obj ) )
		{
			saved = errno;
			ok = lss_false;
		}
	}
	if( lss_false == ok || lss_true == exists )
		unlink( tmp );						/// 실패했거나 이미 있으면 임시 파일 정리
	if( lss_false == ok )
	{
		errno = saved;
		return -1;
	}
	return 0;
}

lss_i32 store_read( const myvcs_repo* repo, lss_cstr hex, lss_str* out_buf, lss_u64* out_len )
{
	char		obj[ PATH_MAX ];
	char		dir[ PATH_MAX ];
	struct stat	st;
	lss_str		buf;
	size_t		total = 0;
	lss_i32		fd;
	lss_i32		saved;
	ssize_t		got = 0;

	do
	{
		if( lss_null != repo && lss_null != hex && lss_null != out_buf && lss_null != out_len )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	if( -1 == store_obj_path( repo, hex, obj, sizeof obj, dir, sizeof dir ) )
		return -1;
	fd = open( obj, O_RDONLY | O_CLOEXEC );
	if( -1 == fd )
		return -1;
	if( -1 == fstat( fd, &st ) )
	{
		saved = errno;
		close( fd );
		errno = saved;
		return -1;
	}
	buf = malloc( (size_t)st.st_size + 1 );
	if( lss_null == buf )
	{
		close( fd );
		errno = ENOMEM;
		return -1;
	}
	while( total < (size_t)st.st_size
		&& 0 < ( got = store_read_some( fd, buf + total, (size_t)st.st_size - total ) ) )
		total += (size_t)got;
	saved = errno;
	close( fd );
	if( 0 > got )
	{
		free( buf );
		errno = saved;
		return -1;
	}
	buf[ total ] = '\0';
	*out_buf = buf;
	*out_len = (lss_u64)total;
	return 0;
}

lss_i32 store_write_to( const myvcs_repo* repo, lss_cstr hex, lss_cstr abs_dest )
{
	char		obj[ PATH_MAX ];
	char		odir[ PATH_MAX ];
	char		parent[ PATH_MAX ];
	size_t		len;
	lss_cstr	slash;

	do
	{
		if( lss_null != repo && lss_null != hex && lss_null != abs_dest && '\0' != abs_dest[ 0 ] )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	if( -1 == store_obj_path( repo, hex, obj, sizeof obj, odir, sizeof odir ) )
		return -1;

	slash = strrchr( abs_dest, '/' );
	if( lss_null == slash )
		strcpy( parent, "." );
	else if( slash == abs_dest )
		strcpy( parent, "/" );
	else
	{
		len = (size_t)( slash - abs_dest );
		if( len >= sizeof parent )
		{
			errno = ENAMETOOLONG;
			return -1;
		}
		memcpy( parent, abs_dest, len );
		parent[ len ] = '\0';
	}
	if( -1 == store_mkdirp( parent ) )
		return -1;
	return store_copy_atomic( obj, parent, abs_dest );
}
