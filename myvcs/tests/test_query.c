#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "t.h"

#define HA "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define HB "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define HC "cccccccccccccccccccccccccccccccccccccccc"

static myvcs_repo* fixture( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	log_append_snapshot( r, MV_EV_BASELINE, "keep.c", lss_null, HA );	/// 1
	log_append_snapshot( r, MV_EV_BASELINE, "gone.c", lss_null, HA );	/// 2
	log_append_commit( r, "초기 상태", lss_true );						/// 3, c0
	log_append_snapshot( r, MV_EV_MODIFY, "keep.c", lss_null, HB );		/// 4
	log_append_snapshot( r, MV_EV_MODIFY, "keep.c", lss_null, HC );		/// 5
	log_append_snapshot( r, MV_EV_DELETE, "gone.c", lss_null, "-" );	/// 6
	log_append_snapshot( r, MV_EV_CREATE, "new.c", lss_null, HB );		/// 7
	log_append_snapshot( r, MV_EV_MODIFY, "flip.c", lss_null, HA );		/// 8 (created)
	log_append_snapshot( r, MV_EV_DELETE, "flip.c", lss_null, "-" );	/// 9 (net: nothing)
	return r;
}

static void test_query_load_and_find( void )
{
	myvcs_repo* r = fixture( ); mv_log lg;
	T_ASSERT( 0 == log_load( r, &lg ) );
	T_ASSERT( 9 == lg.count );
	T_ASSERT( MV_ENTRY_COMMIT == lg.entries[ 2 ].kind && 0 == lg.entries[ 2 ].commit.id );
	const mv_snapshot* s = log_find_snapshot( &lg, 5 );
	T_ASSERT( lss_null != s && MV_EV_MODIFY == s->event );
	T_ASSERT_STR( HC, s->hash );
	T_ASSERT( lss_null == log_find_snapshot( &lg, 3 ) );		/// 커밋 seq
	T_ASSERT( lss_null == log_find_snapshot( &lg, 99 ) );		/// 없는 seq
	log_free( &lg ); repo_close( r );
}

static void test_query_prev_hash( void )
{
	myvcs_repo* r = fixture( ); mv_log lg; log_load( r, &lg );
	lss_i8 h[ 41 ];
	T_ASSERT( 0 == log_prev_hash( &lg, "keep.c", 5, h ) ); T_ASSERT_STR( HB, h );
	T_ASSERT( 0 == log_prev_hash( &lg, "new.c", 7, h ) );  T_ASSERT_STR( "", h );
	T_ASSERT( 0 == log_prev_hash( &lg, "gone.c", 9, h ) ); T_ASSERT_STR( "-", h );
	log_free( &lg ); repo_close( r );
}

static void test_query_pending_summary( void )
{
	myvcs_repo* r = fixture( ); mv_log lg; log_load( r, &lg );
	mv_change* ch; lss_u32 n;
	T_ASSERT( 0 == log_pending( &lg, &ch, &n ) );
	T_ASSERT( 3 == n );												/// flip.c 는 제외
	T_ASSERT_STR( "gone.c", ch[ 0 ].path ); T_ASSERT( MV_CH_DELETED  == ch[ 0 ].status );
	T_ASSERT_STR( "keep.c", ch[ 1 ].path ); T_ASSERT( MV_CH_MODIFIED == ch[ 1 ].status );
	T_ASSERT_STR( HA, ch[ 1 ].base_hash );  T_ASSERT_STR( HC, ch[ 1 ].cur_hash );
	T_ASSERT( 2 == ch[ 1 ].snapshot_count && 5 == ch[ 1 ].last_seq );
	T_ASSERT_STR( "new.c", ch[ 2 ].path );  T_ASSERT( MV_CH_ADDED    == ch[ 2 ].status );
	log_changes_free( ch, n ); log_free( &lg ); repo_close( r );
}

static void test_query_commit_changes( void )
{
	myvcs_repo* r = fixture( );
	log_append_commit( r, "work", lss_false );		/// c1 = 4..9
	mv_log lg; log_load( r, &lg ); mv_change* ch; lss_u32 n;
	T_ASSERT( 0 == log_commit_changes( &lg, 1, &ch, &n ) && 3 == n );
	log_changes_free( ch, n );
	T_ASSERT( 0 == log_pending( &lg, &ch, &n ) && 0 == n );
	T_ASSERT( -1 == log_commit_changes( &lg, 9, &ch, &n ) && ENOENT == errno );
	log_free( &lg ); repo_close( r );
}

static void test_query_rename( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	log_append_snapshot( r, MV_EV_CREATE, "old.c", lss_null, HA );
	log_append_commit( r, "c0", lss_false );
	log_append_snapshot( r, MV_EV_RENAME, "new.c", "old.c", HA );
	mv_log lg; log_load( r, &lg ); mv_change* ch; lss_u32 n;
	log_pending( &lg, &ch, &n );
	T_ASSERT( 1 == n && MV_CH_RENAMED == ch[ 0 ].status );
	T_ASSERT_STR( "new.c", ch[ 0 ].path ); T_ASSERT_STR( "old.c", ch[ 0 ].old_path );
	log_changes_free( ch, n ); log_free( &lg ); repo_close( r );
}

static void test_query_reload_after_commits( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	T_ASSERT( 1 == log_append_snapshot( r, MV_EV_CREATE, "old.c", lss_null, HA ) );		/// 1
	T_ASSERT( 2 == log_append_snapshot( r, MV_EV_CREATE, "keep.c", lss_null, HB ) );	/// 2
	T_ASSERT( 0 == log_append_commit( r, "c0", lss_false ) );							/// 3, c0 = 1..2
	T_ASSERT( 4 == log_append_snapshot( r, MV_EV_MODIFY, "keep.c", lss_null, HC ) );	/// 4
	T_ASSERT( 1 == log_append_commit( r, "c1", lss_false ) );							/// 5, c1 = 4..4
	T_ASSERT( 6 == log_append_snapshot( r, MV_EV_RENAME, "new.c", "old.c", HA ) );		/// 6
	repo_close( r );

	r = repo_open( root, lss_true );
	T_ASSERT( lss_null != r );
	T_ASSERT( 7 == log_append_snapshot( r, MV_EV_MODIFY, "keep.c", lss_null, HB ) );	/// 7
	T_ASSERT( 2 == log_append_commit( r, "c2", lss_false ) );							/// 8, c2 = 6..7
	lss_str text = t_read( t_join( root, ".myvcs/log" ) );
	T_ASSERT( lss_null != text );
	T_ASSERT( lss_null != strstr( text, "\tc2\t6..7\t" ) );
	T_ASSERT( lss_null != strstr( text, "\tc1\t4..4\t" ) );
	free( text );
	repo_close( r );

	r = repo_open( root, lss_false );
	T_ASSERT( lss_null != r );
	T_ASSERT_STR( HA, log_state_hash( r, "new.c" ) );
	T_ASSERT( lss_null == log_state_hash( r, "old.c" ) );
	repo_close( r );
}

void suite_query( void )
{
	T_RUN( test_query_load_and_find );
	T_RUN( test_query_prev_hash );
	T_RUN( test_query_pending_summary );
	T_RUN( test_query_commit_changes );
	T_RUN( test_query_rename );
	T_RUN( test_query_reload_after_commits );
}
