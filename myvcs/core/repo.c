#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/types.h>
#include <unistd.h>

#include "repo_internal.h"

#define REPO_V9FS_MAGIC		0x01021997	/// WSL 의 /mnt/c (9p)
#define REPO_VBOXSF_MAGIC	0x786f4256	/// VirtualBox 공유 폴더

/// 기본 무시 패턴 (ignore.c 의 내장 규칙과 같다)
static lss_cstr g_default_ignore =
	".myvcs\n*.swp\n*.swx\n*~\n.goutputstream-*\n4913\n.myvcs-tmp-*\n";

/// dir + "/" + name 을 out 에 만든다. 잘리면 -1, errno = ENAMETOOLONG
static lss_i32 repo_join( lss_str out, size_t size, lss_cstr dir, lss_cstr name )
{
	int n = snprintf( out, size, "%s/%s", dir, name );

	if( 0 > n || (size_t)n >= size )
	{
		errno = ENAMETOOLONG;
		return -1;
	}
	return 0;
}

/// 새 파일을 만들고 text 를 쓴다(이미 있으면 실패). 성공 0, 실패 -1 (errno 유지)
static lss_i32 repo_write_new( lss_cstr path, lss_cstr text )
{
	size_t	len = strlen( text );
	lss_i32	fd = open( path, O_WRONLY | O_CREAT | O_EXCL, 0644 );
	ssize_t	n = 0;
	lss_i32	saved;

	if( -1 == fd )
		return -1;
	if( 0 < len )
		n = write( fd, text, len );
	saved = errno;
	close( fd );
	if( (ssize_t)len != n )
	{
		errno = ( 0 < len && -1 != n ) ? EIO : saved;
		return -1;
	}
	return 0;
}

lss_i32 repo_create( lss_cstr root )
{
	char	dot[ PATH_MAX ];
	char	path[ PATH_MAX ];
	char	text[ 128 ];

	do
	{
		if( lss_null != root && '\0' != root[ 0 ] )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	if( -1 == repo_join( dot, sizeof dot, root, MV_DIR ) )
		return -1;
	if( -1 == mkdir( dot, 0755 ) )			/// 이미 있으면 EEXIST
		return -1;

	if( -1 == repo_join( path, sizeof path, dot, "objects" ) || -1 == mkdir( path, 0755 ) )
		return -1;

	snprintf( text, sizeof text, "format=%u\ndebounce_ms=%u\nmax_file_mb=%u\n",
		(unsigned)MV_FORMAT_VERSION, (unsigned)MV_DEFAULT_DEBOUNCE_MS, (unsigned)MV_DEFAULT_MAX_FILE_MB );
	if( -1 == repo_join( path, sizeof path, dot, "config" ) || -1 == repo_write_new( path, text ) )
		return -1;
	if( -1 == repo_join( path, sizeof path, dot, "ignore" ) || -1 == repo_write_new( path, g_default_ignore ) )
		return -1;
	if( -1 == repo_join( path, sizeof path, dot, "log" ) || -1 == repo_write_new( path, "" ) )
		return -1;
	return 0;
}

/// config 를 읽어 repo 의 debounce_ms, max_file_bytes 를 채운다. 없거나 잘못된 키는 기본값 유지
static void repo_read_config( myvcs_repo* repo )
{
	char	path[ PATH_MAX ];
	char	line[ 256 ];
	FILE*	fp;

	repo->debounce_ms = MV_DEFAULT_DEBOUNCE_MS;
	repo->max_file_bytes = (lss_u64)MV_DEFAULT_MAX_FILE_MB * 1024 * 1024;
	if( -1 == repo_join( path, sizeof path, repo->dot_dir, "config" ) )
		return;
	fp = fopen( path, "r" );
	if( lss_null == fp )
		return;
	while( lss_null != fgets( line, sizeof line, fp ) )
	{
		lss_str	eq = strchr( line, '=' );
		lss_str	end;
		lss_ulong	val;

		if( lss_null == eq )
			continue;
		*eq = '\0';
		errno = 0;
		val = strtoul( eq + 1, &end, 10 );
		if( 0 != errno || end == eq + 1 || ( '\0' != *end && '\n' != *end && '\r' != *end ) )
			continue;
		if( 0 == strcmp( line, "debounce_ms" ) && 0 < val && val <= 0xFFFFFFFFUL )
			repo->debounce_ms = (lss_u32)val;
		else if( 0 == strcmp( line, "max_file_mb" ) && 0 < val && val <= ( 1UL << 40 ) )
			repo->max_file_bytes = (lss_u64)val * 1024 * 1024;
	}
	fclose( fp );
}

/// open 중간에 실패했을 때 지금까지 만든 것을 해제한다. errno 는 건드리지 않는다
static void repo_discard( myvcs_repo* repo )
{
	lss_i32 saved = errno;

	if( 0 <= repo->lock_fd )
		close( repo->lock_fd );
	if( lss_null != repo->state )
		g_hash_table_destroy( repo->state );
	free( repo->root );
	free( repo->dot_dir );
	free( repo );
	errno = saved;
}

myvcs_repo* repo_open( lss_cstr root, lss_bool writable )
{
	char		resolved[ PATH_MAX ];
	char		path[ PATH_MAX ];
	struct stat	st;
	myvcs_repo*	repo;

	do
	{
		if( lss_null != root && '\0' != root[ 0 ] )
			break;
		errno = EINVAL;
		return lss_null;
	} while( lss_false );

	if( lss_null == realpath( root, resolved ) )
		return lss_null;
	if( -1 == repo_join( path, sizeof path, resolved, MV_DIR ) )
		return lss_null;
	if( -1 == stat( path, &st ) )
		return lss_null;
	if( !S_ISDIR( st.st_mode ) )
	{
		errno = ENOENT;
		return lss_null;
	}

	repo = calloc( 1, sizeof *repo );
	if( lss_null == repo )
		return lss_null;
	repo->lock_fd = -1;
	repo->root = strdup( resolved );
	repo->dot_dir = strdup( path );
	if( lss_null == repo->root || lss_null == repo->dot_dir )
	{
		errno = ENOMEM;
		repo_discard( repo );
		return lss_null;
	}

	repo_read_config( repo );

	if( lss_true == writable )
	{
		if( -1 == repo_join( path, sizeof path, repo->dot_dir, "lock" ) )
		{
			repo_discard( repo );
			return lss_null;
		}
		repo->lock_fd = open( path, O_RDWR | O_CREAT, 0644 );
		if( -1 == repo->lock_fd )
		{
			repo_discard( repo );
			return lss_null;
		}
		if( -1 == flock( repo->lock_fd, LOCK_EX | LOCK_NB ) )
		{
			lss_i32 saved = errno;		/// EWOULDBLOCK 보존

			close( repo->lock_fd );
			repo->lock_fd = -1;
			errno = saved;
			repo_discard( repo );
			return lss_null;
		}
	}

	repo->state = g_hash_table_new_full( g_str_hash, g_str_equal, g_free, g_free );
	if( -1 == log_rebuild_state( repo ) )
	{
		repo_discard( repo );
		return lss_null;
	}
	return repo;
}

void repo_close( myvcs_repo* repo )
{
	if( lss_null == repo )
		return;
	if( 0 <= repo->lock_fd )
		close( repo->lock_fd );			/// 닫으면 flock 도 풀린다
	if( lss_null != repo->state )
		g_hash_table_destroy( repo->state );
	free( repo->root );
	free( repo->dot_dir );
	free( repo );
}

lss_cstr repo_root( const myvcs_repo* repo )
{
	return repo->root;
}

lss_i32 repo_abs_path( const myvcs_repo* repo, lss_cstr rel, lss_str out, lss_u32 size )
{
	do
	{
		if( lss_null != repo && lss_null != rel && lss_null != out && 0 < size )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	return repo_join( out, size, repo->root, rel );
}

lss_i32 repo_find_root( lss_cstr start, lss_str out, lss_u32 size )
{
	char		cur[ PATH_MAX ];
	char		probe[ PATH_MAX ];
	struct stat	st;

	do
	{
		if( lss_null != start && lss_null != out && 0 < size )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	if( lss_null == realpath( start, cur ) )
		return -1;
	for( ;; )
	{
		lss_str slash;

		if( 0 == repo_join( probe, sizeof probe, 0 == strcmp( cur, "/" ) ? "" : cur, MV_DIR )
			&& 0 == stat( probe, &st ) && S_ISDIR( st.st_mode ) )
		{
			size_t len = strlen( cur );

			if( len >= size )
			{
				errno = ENAMETOOLONG;
				return -1;
			}
			memcpy( out, cur, len );
			out[ len ] = '\0';
			return 0;
		}
		if( 0 == strcmp( cur, "/" ) )
			break;
		slash = strrchr( cur, '/' );
		if( lss_null == slash )
			break;
		if( slash == cur )
			cur[ 1 ] = '\0';			/// 루트 "/" 까지 올라왔다
		else
			*slash = '\0';
	}
	errno = ENOENT;
	return -1;
}

lss_u32 repo_debounce_ms( const myvcs_repo* repo )
{
	return repo->debounce_ms;
}

lss_u64 repo_max_file_bytes( const myvcs_repo* repo )
{
	return repo->max_file_bytes;
}

lss_bool repo_on_remote_fs( lss_cstr root )
{
	struct statfs sfs;

	if( lss_null == root || -1 == statfs( root, &sfs ) )
		return lss_false;
	if( REPO_V9FS_MAGIC == (long)sfs.f_type || REPO_VBOXSF_MAGIC == (long)sfs.f_type )
		return lss_true;
	return lss_false;
}
