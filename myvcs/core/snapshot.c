#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "repo_internal.h"

/// snapshot_path 가 out 에 돌려주는 path 문자열 버퍼. 다음 snapshot_path/snapshot_rescan 호출 전까지만 유효
static char g_snap_path[ PATH_MAX ];

/// 상대 경로가 무시 대상인지
static lss_bool snap_ignored( const mv_ignore* ig, lss_cstr rel )
{
	return lss_null != ig && lss_true == ignore_match( ig, rel );
}

/// log 에 스냅샷 한 줄을 쓰고 out 을 채운다. 반환: 1 성공, -1 오류
static lss_i32 snap_record( myvcs_repo* repo, mv_event ev, lss_cstr rel, lss_cstr hash, mv_snapshot* out )
{
	lss_i32 seq = log_append_snapshot( repo, ev, rel, lss_null, hash );

	if( -1 == seq )
		return -1;
	if( lss_null != out )
	{
		memset( out, 0, sizeof *out );
		snprintf( g_snap_path, sizeof g_snap_path, "%s", rel );
		out->seq = (lss_u32)seq;
		out->time = (lss_i64)time( lss_null );
		out->event = ev;
		out->path = g_snap_path;
		out->old_path = lss_null;
		out->restore_from = 0;
		snprintf( out->hash, sizeof out->hash, "%s", hash );
	}
	return 1;
}

lss_i32 snapshot_path( myvcs_repo* repo, const mv_ignore* ig, lss_cstr rel, lss_bool baseline, mv_snapshot* out )
{
	char		apath[ PATH_MAX ];
	char		hash[ MV_HASH_LEN + 1 ];
	struct stat	st;
	lss_cstr	prev;
	lss_bool	missing = lss_false;
	mv_event	ev;

	do
	{
		if( lss_null != repo && lss_null != rel && '\0' != rel[ 0 ] )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	if( lss_true == snap_ignored( ig, rel ) )
		return 0;
	if( -1 == repo_abs_path( repo, rel, apath, sizeof apath ) )
		return -1;

	if( -1 == lstat( apath, &st ) )
	{
		if( ENOENT != errno && ENOTDIR != errno )
			return -1;
		missing = lss_true;
	}
	else
	{
		if( !S_ISREG( st.st_mode ) )					/// 디렉토리, 심볼릭 링크 등은 다루지 않는다
			return 0;
		if( (lss_u64)st.st_size > repo_max_file_bytes( repo ) )
			return 0;
	}

	prev = log_state_hash( repo, rel );

	if( lss_false == missing )
	{
		if( 0 == store_hash_file( apath, hash ) )
		{
			if( lss_null != prev && 0 == strcmp( prev, hash ) )
				return 0;							/// 내용이 같다. 객체를 쓰지 않는다
			if( -1 == store_put( repo, apath, hash ) )	/// 복사하며 다시 해시한 값이 최종 값
			{
				if( ENOENT != errno )
					return -1;
				missing = lss_true;
			}
			else if( lss_null != prev && 0 == strcmp( prev, hash ) )
				return 0;							/// 그 사이에 내용이 바뀌어 상태와 같아진 경우
		}
		else if( ENOENT == errno )
			missing = lss_true;						/// lstat 후 사라졌다
		else
			return -1;
	}

	if( lss_true == missing )
	{
		if( lss_null == prev )
			return 0;
		return snap_record( repo, MV_EV_DELETE, rel, "-", out );
	}

	if( lss_true == baseline )
		ev = MV_EV_BASELINE;
	else if( lss_null == prev )
		ev = MV_EV_CREATE;							/// 상태가 없거나(-1 == log_state_seq) 삭제됐던 경로가 다시 생김
	else
		ev = MV_EV_MODIFY;
	return snap_record( repo, ev, rel, hash, out );
}

/// ---- 재스캔 ----

static gint snap_name_cmp( gconstpointer a, gconstpointer b )
{
	return strcmp( *(lss_cstr const*)a, *(lss_cstr const*)b );
}

/// dir_rel 디렉토리(루트는 "")를 이름 순으로 순회한다. 반환: 만든 스냅샷 수, 이 디렉토리를 못 열면 -1
static lss_i32 snap_walk( myvcs_repo* repo, const mv_ignore* ig, lss_bool baseline,
	mv_snapshot_fn fn, lss_ptr ud, lss_cstr dir_rel )
{
	char			dir_abs[ PATH_MAX ];
	DIR*			dp;
	struct dirent*	de;
	GPtrArray*		names;
	lss_i32			total = 0;
	guint			i;

	if( '\0' == dir_rel[ 0 ] )
		snprintf( dir_abs, sizeof dir_abs, "%s", repo_root( repo ) );
	else if( -1 == repo_abs_path( repo, dir_rel, dir_abs, sizeof dir_abs ) )
		return -1;
	dp = opendir( dir_abs );
	if( lss_null == dp )
		return -1;

	names = g_ptr_array_new_with_free_func( g_free );
	while( lss_null != ( de = readdir( dp ) ) )
	{
		if( 0 == strcmp( de->d_name, "." ) || 0 == strcmp( de->d_name, ".." ) )
			continue;
		g_ptr_array_add( names, g_strdup( de->d_name ) );
	}
	closedir( dp );
	g_ptr_array_sort( names, snap_name_cmp );

	for( i = 0; i < names->len; i++ )
	{
		lss_cstr	name = g_ptr_array_index( names, i );
		char		rel[ PATH_MAX ];
		char		apath[ PATH_MAX ];
		struct stat	st;
		int			n;

		n = '\0' == dir_rel[ 0 ] ? snprintf( rel, sizeof rel, "%s", name )
			: snprintf( rel, sizeof rel, "%s/%s", dir_rel, name );
		if( 0 > n || (size_t)n >= sizeof rel )
			continue;								/// 너무 긴 경로는 건너뛴다
		if( lss_true == snap_ignored( ig, rel ) )
			continue;
		if( -1 == repo_abs_path( repo, rel, apath, sizeof apath ) || -1 == lstat( apath, &st ) )
			continue;
		if( S_ISDIR( st.st_mode ) )
		{
			lss_i32 sub = snap_walk( repo, ig, baseline, fn, ud, rel );

			if( 0 < sub )
				total += sub;						/// 읽을 수 없는 하위 디렉토리(-1)는 건너뛴다
		}
		else if( S_ISREG( st.st_mode ) )
		{
			mv_snapshot snap;

			if( 1 == snapshot_path( repo, ig, rel, baseline, &snap ) )
			{
				total++;
				if( lss_null != fn )
					fn( &snap, ud );
			}
		}
	}
	g_ptr_array_free( names, TRUE );
	return total;
}

/// log_state_foreach 콜백. 상태 테이블을 순회하는 중에 log 에 쓰면 안 되므로 경로만 모은다
static void snap_collect( lss_cstr path, lss_cstr hash, lss_ptr ud )
{
	( void )hash;
	g_ptr_array_add( (GPtrArray*)ud, g_strdup( path ) );
}

lss_i32 snapshot_rescan( myvcs_repo* repo, const mv_ignore* ig, lss_bool baseline, mv_snapshot_fn fn, lss_ptr ud )
{
	GPtrArray*	tracked;
	lss_i32		total;
	guint		i;

	do
	{
		if( lss_null != repo )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	total = snap_walk( repo, ig, baseline, fn, ud, "" );
	if( -1 == total )
		return -1;

	tracked = g_ptr_array_new_with_free_func( g_free );
	log_state_foreach( repo, "", snap_collect, tracked );
	for( i = 0; i < tracked->len; i++ )
	{
		lss_cstr	rel = g_ptr_array_index( tracked, i );
		char		apath[ PATH_MAX ];
		struct stat	st;
		mv_snapshot	snap;

		if( -1 == repo_abs_path( repo, rel, apath, sizeof apath ) )
			continue;
		if( 0 == lstat( apath, &st ) || ( ENOENT != errno && ENOTDIR != errno ) )
			continue;								/// 아직 있거나 확인할 수 없는 경로
		if( 1 == snapshot_path( repo, ig, rel, baseline, &snap ) )
		{
			total++;
			if( lss_null != fn )
				fn( &snap, ud );
		}
	}
	g_ptr_array_free( tracked, TRUE );
	return total;
}

lss_i32 myvcs_init( lss_cstr root )
{
	myvcs_repo*	repo;
	mv_ignore*	ig;
	lss_i32		ret;

	do
	{
		if( lss_null != root && '\0' != root[ 0 ] )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	if( -1 == repo_create( root ) )
		return -1;
	repo = repo_open( root, lss_true );
	if( lss_null == repo )
		return -1;									/// 부분적으로 만들어진 .myvcs 는 남는다
	ig = ignore_new( root );
	if( lss_null == ig )
	{
		repo_close( repo );
		errno = ENOMEM;
		return -1;
	}
	ret = snapshot_rescan( repo, ig, lss_true, lss_null, lss_null );
	if( -1 != ret )
		ret = log_append_commit( repo, "초기 상태", lss_true );
	ignore_free( ig );
	repo_close( repo );
	return -1 == ret ? -1 : 0;
}
