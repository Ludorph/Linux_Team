#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <glib.h>

#include "t.h"
#include "../gui/recent.h"

static lss_str mkdir_in( lss_cstr base, lss_cstr name )
{
	lss_str p = t_join( base, name );

	mkdir( p, 0755 );
	return p;
}

static void test_recent_missing_file( void )
{
	lss_str		d = t_tmpdir( );
	lss_str*	list = gv_recent_load( t_join( d, "nope/recent.ini" ) );

	T_ASSERT( lss_null != list && lss_null == list[ 0 ] );
	g_strfreev( list );
}

static void test_recent_order_and_dedup( void )
{
	lss_str		d = t_tmpdir( );
	lss_str		ini = t_join( d, "cfg/myvcs/recent.ini" );			/// 부모 폴더 자동 생성
	lss_str		a = mkdir_in( d, "a" );
	lss_str		b = mkdir_in( d, "b" );
	lss_str		c = mkdir_in( d, "c" );
	lss_str*	list;

	T_ASSERT( 0 == gv_recent_push( ini, a ) );
	T_ASSERT( 0 == gv_recent_push( ini, b ) );
	T_ASSERT( 0 == gv_recent_push( ini, c ) );
	list = gv_recent_load( ini );
	T_ASSERT( 3 == g_strv_length( list ) );
	T_ASSERT_STR( c, list[ 0 ] ); T_ASSERT_STR( b, list[ 1 ] ); T_ASSERT_STR( a, list[ 2 ] );
	g_strfreev( list );

	T_ASSERT( 0 == gv_recent_push( ini, a ) );						/// 다시 열면 맨 앞으로, 중복 없음
	list = gv_recent_load( ini );
	T_ASSERT( 3 == g_strv_length( list ) );
	T_ASSERT_STR( a, list[ 0 ] ); T_ASSERT_STR( c, list[ 1 ] ); T_ASSERT_STR( b, list[ 2 ] );
	g_strfreev( list );
}

static void test_recent_cap_and_missing_dirs( void )
{
	lss_str		d = t_tmpdir( );
	lss_str		ini = t_join( d, "recent.ini" );
	lss_str*	list;
	lss_str		names[ 6 ];
	lss_i32		i;

	for( i = 0; i < 6; i++ )
	{
		lss_i8 name[ 8 ];

		snprintf( name, sizeof name, "d%d", i );
		names[ i ] = mkdir_in( d, name );
		T_ASSERT( 0 == gv_recent_push( ini, names[ i ] ) );
	}
	list = gv_recent_load( ini );
	T_ASSERT( GV_RECENT_MAX == g_strv_length( list ) );
	T_ASSERT_STR( names[ 5 ], list[ 0 ] );							/// 가장 오래된 d0 이 빠짐
	g_strfreev( list );

	rmdir( names[ 5 ] );											/// 지운 폴더는 목록에서 빠진다
	list = gv_recent_load( ini );
	T_ASSERT( GV_RECENT_MAX - 1 == g_strv_length( list ) );
	T_ASSERT_STR( names[ 4 ], list[ 0 ] );
	g_strfreev( list );
}

static void test_probe_new_folder( void )
{
	lss_str			d = t_tmpdir( );
	gv_folder_info	info;
	lss_i32			fd;

	t_write( t_join( d, "a.c" ), "a" );
	t_write( t_join( d, "src/b.c" ), "b" );
	t_write( t_join( d, ".a.c.swp" ), "x" );						/// 무시 대상
	t_write( t_join( d, ".myvcsignore" ), "build\n" );
	t_write( t_join( d, "build/out.o" ), "o" );						/// 사용자 무시 규칙
	symlink( "a.c", t_join( d, "link.c" ) );						/// 심볼릭 링크 제외
	fd = open( t_join( d, "big.bin" ), O_WRONLY | O_CREAT, 0644 );	/// 10MB 초과 제외
	T_ASSERT( -1 != fd && 0 == ftruncate( fd, 11LL * 1024 * 1024 ) );
	close( fd );

	T_ASSERT( 0 == gv_folder_probe( d, &info ) );
	T_ASSERT( lss_null == info.repo_root );
	T_ASSERT( 3 == info.file_count && lss_false == info.count_capped );	/// a.c, src/b.c, .myvcsignore
	T_ASSERT( lss_false == info.remote_fs );
	gv_folder_info_clear( &info );
}

static void test_probe_existing_repo( void )
{
	lss_str			d = t_tmpdir( );
	lss_str			sub;
	gv_folder_info	info;

	t_write( t_join( d, "x/y/z.c" ), "z" );
	T_ASSERT( 0 == myvcs_init( d ) );
	T_ASSERT( 0 == gv_folder_probe( d, &info ) );
	T_ASSERT_STR( d, info.repo_root );
	gv_folder_info_clear( &info );

	sub = t_join( d, "x/y" );										/// 하위 폴더를 골라도 상위 저장소를 찾는다
	T_ASSERT( 0 == gv_folder_probe( sub, &info ) );
	T_ASSERT_STR( d, info.repo_root );
	gv_folder_info_clear( &info );
}

static void test_probe_not_a_folder( void )
{
	lss_str			d = t_tmpdir( );
	gv_folder_info	info;

	t_write( t_join( d, "f.txt" ), "f" );
	T_ASSERT( -1 == gv_folder_probe( t_join( d, "f.txt" ), &info ) && ENOTDIR == errno );
	T_ASSERT( -1 == gv_folder_probe( t_join( d, "none" ), &info ) && ENOENT == errno );
}

void suite_recent( void )
{
	T_RUN( test_recent_missing_file );
	T_RUN( test_recent_order_and_dedup );
	T_RUN( test_recent_cap_and_missing_dirs );
	T_RUN( test_probe_new_folder );
	T_RUN( test_probe_existing_repo );
	T_RUN( test_probe_not_a_folder );
}
