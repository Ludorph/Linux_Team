#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "t.h"

static void test_snapshot_create_modify_same_delete( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	mv_snapshot s;
	t_write( t_join( root, "a.txt" ), "v1" );
	T_ASSERT( 1 == snapshot_path( r, ig, "a.txt", lss_false, &s ) && MV_EV_CREATE == s.event );
	T_ASSERT( 0 == snapshot_path( r, ig, "a.txt", lss_false, &s ) );		/// 같은 내용
	t_write( t_join( root, "a.txt" ), "v2" );
	T_ASSERT( 1 == snapshot_path( r, ig, "a.txt", lss_false, &s ) && MV_EV_MODIFY == s.event );
	unlink( t_join( root, "a.txt" ) );
	T_ASSERT( 1 == snapshot_path( r, ig, "a.txt", lss_false, &s ) && MV_EV_DELETE == s.event );
	T_ASSERT_STR( "-", s.hash );
	T_ASSERT( 0 == snapshot_path( r, ig, "a.txt", lss_false, &s ) );		/// 이미 삭제됨
	ignore_free( ig ); repo_close( r );
}

static void test_snapshot_ignored_and_too_big( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	mv_snapshot s;
	t_write( t_join( root, ".a.txt.swp" ), "x" );
	T_ASSERT( 0 == snapshot_path( r, ig, ".a.txt.swp", lss_false, &s ) );
	lss_i32 fd = open( t_join( root, "big.bin" ), O_WRONLY | O_CREAT, 0644 );
	ftruncate( fd, 11LL * 1024 * 1024 ); close( fd );
	T_ASSERT( 0 == snapshot_path( r, ig, "big.bin", lss_false, &s ) );
	ignore_free( ig ); repo_close( r );
}

static void test_snapshot_empty_file( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	mv_snapshot s; t_write( t_join( root, "empty" ), "" );
	T_ASSERT( 1 == snapshot_path( r, ig, "empty", lss_false, &s ) );
	ignore_free( ig ); repo_close( r );
}

static void test_myvcs_init_baseline_and_c0( void )
{
	lss_str root = t_tmpdir( );
	t_write( t_join( root, "a.c" ), "a" ); t_write( t_join( root, "src/b.c" ), "b" );
	T_ASSERT( 0 == myvcs_init( root ) );
	myvcs_repo* r = repo_open( root, lss_false ); mv_log lg; log_load( r, &lg );
	T_ASSERT( 3 == lg.count );												/// baseline 2 + c0
	T_ASSERT( MV_EV_BASELINE == lg.entries[ 0 ].snap.event );
	T_ASSERT( MV_ENTRY_COMMIT == lg.entries[ 2 ].kind && 0 == lg.entries[ 2 ].commit.id );
	mv_change* ch; lss_u32 n; log_pending( &lg, &ch, &n ); T_ASSERT( 0 == n );
	log_free( &lg ); repo_close( r );
}

static void test_myvcs_init_empty_dir( void )
{
	lss_str root = t_tmpdir( );
	T_ASSERT( 0 == myvcs_init( root ) );
	myvcs_repo* r = repo_open( root, lss_false ); mv_log lg; log_load( r, &lg );
	T_ASSERT( 1 == lg.count && MV_ENTRY_COMMIT == lg.entries[ 0 ].kind );
	log_free( &lg ); repo_close( r );
}

static void test_rescan_detects_offline_changes( void )
{
	lss_str root = t_tmpdir( );
	t_write( t_join( root, "a.c" ), "a" ); t_write( t_join( root, "b.c" ), "b" );
	myvcs_init( root );
	t_write( t_join( root, "a.c" ), "a2" ); unlink( t_join( root, "b.c" ) );
	t_write( t_join( root, "c.c" ), "c" );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	T_ASSERT( 3 == snapshot_rescan( r, ig, lss_false, lss_null, lss_null ) );
	T_ASSERT( 0 == snapshot_rescan( r, ig, lss_false, lss_null, lss_null ) );	/// 두 번째는 변화 없음
	ignore_free( ig ); repo_close( r );
}

void suite_snapshot( void )
{
	T_RUN( test_snapshot_create_modify_same_delete );
	T_RUN( test_snapshot_ignored_and_too_big );
	T_RUN( test_snapshot_empty_file );
	T_RUN( test_myvcs_init_baseline_and_c0 );
	T_RUN( test_myvcs_init_empty_dir );
	T_RUN( test_rescan_detects_offline_changes );
}
