/// 최근 폴더 목록(GKeyFile)과 폴더 조사. GTK 를 쓰지 않는다
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "recent.h"

#define GV_RECENT_GROUP		"recent"
#define GV_RECENT_KEY		"paths"

/// ---- 최근 폴더 ----

/// ini 에서 목록을 읽어 지금 있는 폴더만 남긴다. 항상 lss_null 로 끝나는 배열을 돌려준다
lss_str* gv_recent_load( lss_cstr ini_path )
{
	GKeyFile*	kf = g_key_file_new( );
	GPtrArray*	out = g_ptr_array_new( );
	lss_str*	raw = lss_null;
	gsize		n = 0;
	gsize		i;

	if( lss_null != ini_path && g_key_file_load_from_file( kf, ini_path, G_KEY_FILE_NONE, lss_null ) )
		raw = g_key_file_get_string_list( kf, GV_RECENT_GROUP, GV_RECENT_KEY, &n, lss_null );
	for( i = 0; i < n && out->len < GV_RECENT_MAX; i++ )
	{
		if( '\0' != raw[ i ][ 0 ] && g_file_test( raw[ i ], G_FILE_TEST_IS_DIR ) )
			g_ptr_array_add( out, g_strdup( raw[ i ] ) );
	}
	g_ptr_array_add( out, lss_null );
	g_strfreev( raw );
	g_key_file_free( kf );
	return (lss_str*)g_ptr_array_free( out, FALSE );
}

lss_i32 gv_recent_push( lss_cstr ini_path, lss_cstr root )
{
	lss_str*	old;
	lss_cstr	list[ GV_RECENT_MAX ];
	gsize		n = 0;
	GKeyFile*	kf;
	lss_str		dir;
	gboolean	ok;
	gsize		i;

	do
	{
		if( lss_null != ini_path && lss_null != root && '\0' != root[ 0 ] )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	old = gv_recent_load( ini_path );
	list[ n++ ] = root;
	for( i = 0; lss_null != old[ i ] && n < GV_RECENT_MAX; i++ )
	{
		if( 0 != strcmp( old[ i ], root ) )
			list[ n++ ] = old[ i ];
	}

	dir = g_path_get_dirname( ini_path );
	if( -1 == g_mkdir_with_parents( dir, 0700 ) )
	{
		lss_i32 saved = errno;

		g_free( dir );
		g_strfreev( old );
		errno = saved;
		return -1;
	}
	g_free( dir );

	kf = g_key_file_new( );
	g_key_file_set_string_list( kf, GV_RECENT_GROUP, GV_RECENT_KEY, list, n );
	ok = g_key_file_save_to_file( kf, ini_path, lss_null );
	g_key_file_free( kf );
	g_strfreev( old );
	if( !ok )
	{
		errno = EIO;
		return -1;
	}
	return 0;
}

/// ---- 폴더 조사 ----

typedef struct gv_walk
{
	lss_cstr			root;
	const mv_ignore*	ig;
	lss_u64				max_bytes;
	gv_folder_info*		info;
} gv_walk;

/// rel 아래(빈 문자열이면 루트)의 정규 파일을 센다. snapshot_rescan 과 같은 규칙: 무시 대상·심볼릭 링크·큰 파일 제외
static void gv_count_files( gv_walk* w, lss_cstr rel )
{
	char			dpath[ PATH_MAX ];
	DIR*			dir;
	struct dirent*	de;

	if( '\0' == rel[ 0 ] )
		snprintf( dpath, sizeof dpath, "%s", w->root );
	else if( (size_t)snprintf( dpath, sizeof dpath, "%s/%s", w->root, rel ) >= sizeof dpath )
		return;
	dir = opendir( dpath );
	if( lss_null == dir )
		return;									/// 권한이 없는 폴더 등은 건너뛴다
	while( lss_null != ( de = readdir( dir ) ) && lss_false == w->info->count_capped )
	{
		char		child[ PATH_MAX ];
		char		apath[ PATH_MAX ];
		struct stat	st;

		if( 0 == strcmp( de->d_name, "." ) || 0 == strcmp( de->d_name, ".." ) )
			continue;
		if( '\0' == rel[ 0 ] )
			snprintf( child, sizeof child, "%s", de->d_name );
		else if( (size_t)snprintf( child, sizeof child, "%s/%s", rel, de->d_name ) >= sizeof child )
			continue;
		if( lss_true == ignore_match( w->ig, child ) )
			continue;
		if( (size_t)snprintf( apath, sizeof apath, "%s/%s", w->root, child ) >= sizeof apath
			|| -1 == lstat( apath, &st ) )
			continue;
		if( S_ISDIR( st.st_mode ) )
			gv_count_files( w, child );
		else if( S_ISREG( st.st_mode ) && (lss_u64)st.st_size <= w->max_bytes )
		{
			w->info->file_count++;
			if( GV_PROBE_COUNT_MAX <= w->info->file_count )
				w->info->count_capped = lss_true;
		}
	}
	closedir( dir );
}

lss_i32 gv_folder_probe( lss_cstr path, gv_folder_info* out )
{
	char		real[ PATH_MAX ];
	char		root[ PATH_MAX ];
	struct stat	st;
	gv_walk		w;
	mv_ignore*	ig;

	do
	{
		if( lss_null != path && lss_null != out )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	memset( out, 0, sizeof *out );
	if( -1 == stat( path, &st ) )
		return -1;
	if( !S_ISDIR( st.st_mode ) )
	{
		errno = ENOTDIR;
		return -1;
	}
	if( lss_null == realpath( path, real ) )
		return -1;
	out->remote_fs = repo_on_remote_fs( real );

	if( 0 == repo_find_root( real, root, sizeof root ) )
	{
		out->repo_root = g_strdup( root );
		return 0;
	}

	ig = ignore_new( real );
	if( lss_null == ig )
	{
		errno = ENOMEM;
		return -1;
	}
	w.root = real;
	w.ig = ig;
	w.max_bytes = (lss_u64)MV_DEFAULT_MAX_FILE_MB * 1024 * 1024;
	w.info = out;
	gv_count_files( &w, "" );
	ignore_free( ig );
	return 0;
}

void gv_folder_info_clear( gv_folder_info* info )
{
	if( lss_null == info )
		return;
	g_free( info->repo_root );
	memset( info, 0, sizeof *info );
}
