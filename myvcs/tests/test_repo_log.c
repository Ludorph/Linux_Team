#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "t.h"

static void test_repo_create_and_open( void )
{
	lss_str root = t_tmpdir( );
	T_ASSERT( 0 == repo_create( root ) );
	T_ASSERT( -1 == repo_create( root ) && EEXIST == errno );
	myvcs_repo* r = repo_open( root, lss_true );
	T_ASSERT( lss_null != r );
	T_ASSERT( 300 == repo_debounce_ms( r ) );
	T_ASSERT( 10ULL * 1024 * 1024 == repo_max_file_bytes( r ) );
	repo_close( r );
}

static void test_repo_lock_single_writer( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* a = repo_open( root, lss_true );
	T_ASSERT( lss_null == repo_open( root, lss_true ) && EWOULDBLOCK == errno );
	myvcs_repo* ro = repo_open( root, lss_false );
	T_ASSERT( lss_null != ro );
	repo_close( ro ); repo_close( a );
	a = repo_open( root, lss_true ); T_ASSERT( lss_null != a ); repo_close( a );
}

static void test_repo_find_root( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	t_write( t_join( root, "a/b/c.txt" ), "x" );
	lss_i8 out[ 4096 ];
	T_ASSERT( 0 == repo_find_root( t_join( root, "a/b" ), out, sizeof out ) );
	T_ASSERT_STR( root, out );
}

static void test_log_seq_and_state( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	lss_cstr h1 = "1111111111111111111111111111111111111111";
	lss_cstr h2 = "2222222222222222222222222222222222222222";
	T_ASSERT( 1 == log_append_snapshot( r, MV_EV_CREATE, "a.txt", lss_null, h1 ) );
	T_ASSERT( 2 == log_append_snapshot( r, MV_EV_MODIFY, "a.txt", lss_null, h2 ) );
	T_ASSERT_STR( h2, log_state_hash( r, "a.txt" ) );
	T_ASSERT( 2 == log_state_seq( r, "a.txt" ) );
	T_ASSERT( 3 == log_append_snapshot( r, MV_EV_DELETE, "a.txt", lss_null, "-" ) );
	T_ASSERT( lss_null == log_state_hash( r, "a.txt" ) );
	repo_close( r );
	r = repo_open( root, lss_false );		/// 재로드 후에도 같아야 함
	T_ASSERT( lss_null == log_state_hash( r, "a.txt" ) );
	T_ASSERT( 3 == log_state_seq( r, "a.txt" ) );
	repo_close( r );
}

static void test_log_commit_ranges( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	T_ASSERT( 0 == log_append_commit( r, "초기 상태", lss_true ) );		/// 빈 c0
	T_ASSERT( -1 == log_append_commit( r, "nothing", lss_false ) && ENOENT == errno );
	log_append_snapshot( r, MV_EV_CREATE, "a.txt", lss_null, "1111111111111111111111111111111111111111" );
	T_ASSERT( 1 == log_append_commit( r, "first", lss_false ) );
	lss_str text = t_read( t_join( root, ".myvcs/log" ) );
	T_ASSERT( lss_null != strstr( text, "\tc0\t1..0\t초기 상태\n" ) );
	T_ASSERT( lss_null != strstr( text, "\tc1\t2..2\tfirst\n" ) );
	repo_close( r );
}

static void test_log_commit_message_sanitized( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	log_append_commit( r, "line1\nline2\tend", lss_true );
	lss_str text = t_read( t_join( root, ".myvcs/log" ) );
	T_ASSERT( lss_null != strstr( text, "\tline1 line2 end\n" ) );
	repo_close( r );
}

static void test_log_unicode_space_path( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	lss_cstr h = "3333333333333333333333333333333333333333";
	log_append_snapshot( r, MV_EV_CREATE, "문서/보고서 초안.txt", lss_null, h );
	repo_close( r );
	r = repo_open( root, lss_false );
	T_ASSERT_STR( h, log_state_hash( r, "문서/보고서 초안.txt" ) );
	repo_close( r );
}

void suite_repo_log( void )
{
	T_RUN( test_repo_create_and_open );
	T_RUN( test_repo_lock_single_writer );
	T_RUN( test_repo_find_root );
	T_RUN( test_log_seq_and_state );
	T_RUN( test_log_commit_ranges );
	T_RUN( test_log_commit_message_sanitized );
	T_RUN( test_log_unicode_space_path );
}
