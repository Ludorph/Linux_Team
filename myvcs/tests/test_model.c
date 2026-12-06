#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <glib.h>

#include "t.h"
#include "../gui/model.h"

/// seq1 baseline a.c, seq2 c0, seq3 modify a.c, seq4 c1, seq5 create b.c (미커밋)
static gv_model* fixture( lss_str* root_out )
{
	lss_str		root = t_tmpdir( );
	gv_model*	m;
	mv_ignore*	ig;

	t_write( t_join( root, "a.c" ), "v1\n" );
	myvcs_init( root );
	m = gv_model_open( root, lss_true );
	ig = ignore_new( root );
	t_write( t_join( root, "a.c" ), "v2\n" );
	snapshot_path( gv_model_repo( m ), ig, "a.c", lss_false, lss_null );
	log_append_commit( gv_model_repo( m ), "두 번째", lss_false );
	t_write( t_join( root, "b.c" ), "new\n" );
	snapshot_path( gv_model_repo( m ), ig, "b.c", lss_false, lss_null );
	ignore_free( ig );
	gv_model_reload( m );
	*root_out = root;
	return m;
}

/// 로컬 시간대의 날짜·시각을 unix 초로 (시간대와 상관없이 같은 결과가 나오도록)
static lss_i64 local_time( lss_i32 y, lss_i32 mo, lss_i32 d, lss_i32 h, lss_i32 mi )
{
	GDateTime*	dt = g_date_time_new_local( y, mo, d, h, mi, 0 );
	lss_i64		t = g_date_time_to_unix( dt );

	g_date_time_unref( dt );
	return t;
}

static void test_model_open_missing( void )
{
	lss_str root = t_tmpdir( );

	T_ASSERT( lss_null == gv_model_open( root, lss_true ) && ENOENT == errno );
}

static void test_model_rows_order( void )
{
	lss_str			root;
	gv_model*		m = fixture( &root );
	lss_u32			n;
	const gv_row*	rows = gv_model_rows( m, &n );

	T_ASSERT( 4 == n );												/// baseline 은 행 없음
	T_ASSERT( GV_ROW_SNAPSHOT == rows[ 0 ].kind && 5 == rows[ 0 ].snap->seq && -1 == rows[ 0 ].parent );
	T_ASSERT( GV_ROW_COMMIT   == rows[ 1 ].kind && 1 == rows[ 1 ].commit->id && 1 == rows[ 1 ].count );
	T_ASSERT( -1 == rows[ 1 ].parent );
	T_ASSERT( GV_ROW_SNAPSHOT == rows[ 2 ].kind && 3 == rows[ 2 ].snap->seq && 1 == rows[ 2 ].parent );
	T_ASSERT( GV_ROW_COMMIT   == rows[ 3 ].kind && 0 == rows[ 3 ].commit->id && 1 == rows[ 3 ].count );
	T_ASSERT( 0 < rows[ 0 ].time );
	gv_model_close( m );
}

static void test_model_offline_group( void )
{
	lss_str			root;
	gv_model*		m = fixture( &root );
	mv_ignore*		ig = ignore_new( root );
	lss_u32			n;
	const gv_row*	rows;

	t_write( t_join( root, "c.c" ), "c\n" );
	snapshot_path( gv_model_repo( m ), ig, "c.c", lss_false, lss_null );	/// 6 (시작 스캔)
	t_write( t_join( root, "d.c" ), "d\n" );
	snapshot_path( gv_model_repo( m ), ig, "d.c", lss_false, lss_null );	/// 7 (시작 스캔)
	gv_model_mark_offline( m, 6 );
	gv_model_mark_offline( m, 7 );
	t_write( t_join( root, "e.c" ), "e\n" );
	snapshot_path( gv_model_repo( m ), ig, "e.c", lss_false, lss_null );	/// 8 (실시간)
	ignore_free( ig );
	gv_model_reload( m );

	rows = gv_model_rows( m, &n );
	T_ASSERT( 8 == n );
	T_ASSERT( GV_ROW_SNAPSHOT == rows[ 0 ].kind && 8 == rows[ 0 ].snap->seq );
	T_ASSERT( GV_ROW_OFFLINE  == rows[ 1 ].kind && 2 == rows[ 1 ].count && 7 == rows[ 1 ].snap->seq );
	T_ASSERT( 7 == rows[ 2 ].snap->seq && 1 == rows[ 2 ].parent );
	T_ASSERT( 6 == rows[ 3 ].snap->seq && 1 == rows[ 3 ].parent );
	T_ASSERT( 5 == rows[ 4 ].snap->seq && -1 == rows[ 4 ].parent );
	T_ASSERT( GV_ROW_COMMIT == rows[ 5 ].kind );
	gv_model_close( m );
}

static void test_model_summary( void )
{
	lss_str		root;
	gv_model*	m = fixture( &root );
	gv_summary	s = gv_model_summary( m );

	T_ASSERT( 2 == s.commits && 1 == s.pending && 2 == s.tracked && 0 < s.last_change );
	gv_model_close( m );
}

static void test_model_commit_files( void )
{
	lss_str		root;
	gv_model*	m = fixture( &root );
	mv_change*	ch;
	lss_u32		n;

	T_ASSERT( 0 == gv_model_commit_files( m, 1, &ch, &n ) && 1 == n );
	T_ASSERT_STR( "a.c", ch[ 0 ].path );
	T_ASSERT( MV_CH_MODIFIED == ch[ 0 ].status && 3 == ch[ 0 ].last_seq );
	log_changes_free( ch, n );
	T_ASSERT( 0 == gv_model_pending( m, &ch, &n ) && 1 == n && MV_CH_ADDED == ch[ 0 ].status );
	log_changes_free( ch, n );
	gv_model_close( m );
}

static void test_model_diff_snapshot( void )
{
	lss_str		root;
	gv_model*	m = fixture( &root );
	gv_diff_doc	d;

	T_ASSERT( 0 == gv_diff_snapshot( m, 3, &d ) );
	T_ASSERT( 2 == d.diff.count );
	T_ASSERT( '-' == d.diff.lines[ 0 ].op && 0 == strncmp( "v1", d.diff.lines[ 0 ].text, 2 ) );
	T_ASSERT( '+' == d.diff.lines[ 1 ].op && 0 == strncmp( "v2", d.diff.lines[ 1 ].text, 2 ) );
	gv_diff_doc_free( &d );
	T_ASSERT( 0 == gv_diff_snapshot( m, 5, &d ) && lss_true == d.a_missing && lss_false == d.b_missing );	/// 새 파일
	gv_diff_doc_free( &d );
	T_ASSERT( -1 == gv_diff_snapshot( m, 4, &d ) && EINVAL == errno );	/// 커밋 seq
	gv_model_close( m );
}

static void test_model_diff_rename( void )
{
	lss_str		root = t_tmpdir( );
	gv_model*	m;
	gv_diff_doc	d;
	lss_i8		h[ MV_HASH_LEN + 1 ];								/// state 포인터는 append 중 해제될 수 있어 복사

	t_write( t_join( root, "old.c" ), "body\n" );
	myvcs_init( root );												/// 1 baseline old.c, 2 c0
	m = gv_model_open( root, lss_true );
	snprintf( h, sizeof h, "%s", log_state_hash( gv_model_repo( m ), "old.c" ) );
	rename( t_join( root, "old.c" ), t_join( root, "new.c" ) );
	log_append_snapshot( gv_model_repo( m ), MV_EV_RENAME, "new.c", "old.c", h );
	gv_model_reload( m );
	T_ASSERT( 0 == gv_diff_snapshot( m, 3, &d ) );
	T_ASSERT( lss_false == d.a_missing && 1 == d.diff.count && ' ' == d.diff.lines[ 0 ].op );
	gv_diff_doc_free( &d );
	gv_model_close( m );
}

static void test_model_diff_hashes_and_disk( void )
{
	lss_str		root;
	gv_model*	m = fixture( &root );
	gv_diff_doc	d;
	lss_i8		h[ MV_HASH_LEN + 1 ];

	snprintf( h, sizeof h, "%s", log_state_hash( gv_model_repo( m ), "a.c" ) );
	T_ASSERT( 0 == gv_diff_hashes( m, "", h, &d ) && lss_true == d.a_missing && 1 == d.diff.count );
	gv_diff_doc_free( &d );
	T_ASSERT( 0 == gv_diff_hashes( m, h, "-", &d ) && lss_true == d.b_missing && '-' == d.diff.lines[ 0 ].op );
	gv_diff_doc_free( &d );

	t_write( t_join( root, "a.c" ), "v3\n" );							/// 아직 스냅샷 없음
	T_ASSERT( 0 == gv_diff_to_disk( m, h, "a.c", &d ) && 2 == d.diff.count );
	gv_diff_doc_free( &d );
	unlink( t_join( root, "a.c" ) );
	T_ASSERT( 0 == gv_diff_to_disk( m, h, "a.c", &d ) && lss_true == d.b_missing );
	gv_diff_doc_free( &d );
	gv_model_close( m );
}

static void test_model_diff_binary( void )
{
	lss_str		root;
	gv_model*	m = fixture( &root );
	gv_diff_doc	d;
	lss_i32		fd;

	fd = open( t_join( root, "x.bin" ), O_WRONLY | O_CREAT | O_TRUNC, 0644 );
	T_ASSERT( -1 != fd && 3 == write( fd, "P\0K", 3 ) );
	close( fd );
	T_ASSERT( 0 == gv_diff_to_disk( m, "", "x.bin", &d ) && lss_true == d.diff.binary && 0 == d.diff.count );
	gv_diff_doc_free( &d );
	gv_model_close( m );
}

static void test_model_commit_rules( void )
{
	lss_str		root;
	gv_model*	m = fixture( &root );

	T_ASSERT( -1 == gv_commit( m, lss_null, "  \t" ) && EINVAL == errno );
	T_ASSERT( -1 == gv_commit( m, lss_null, lss_null ) && EINVAL == errno );
	T_ASSERT( 2 == gv_commit( m, lss_null, "  세 번째  " ) );
	T_ASSERT( -1 == gv_commit( m, lss_null, "또" ) && ENOENT == errno );
	gv_model_reload( m );
	T_ASSERT( 0 == gv_model_summary( m ).pending );
	lss_u32 n;
	const gv_row* rows = gv_model_rows( m, &n );
	T_ASSERT( GV_ROW_COMMIT == rows[ 0 ].kind );
	T_ASSERT_STR( "세 번째", rows[ 0 ].commit->message );			/// 앞뒤 공백 제거
	gv_model_close( m );
}

/// 새로 만든 b.c 를 지워서 미커밋 스냅샷은 2개지만 바뀐 파일은 없다 → 커밋하지 않는다
static void test_model_commit_net_zero( void )
{
	lss_str		root;
	gv_model*	m = fixture( &root );
	mv_ignore*	ig = ignore_new( root );
	gv_summary	s;

	unlink( t_join( root, "b.c" ) );
	snapshot_path( gv_model_repo( m ), ig, "b.c", lss_false, lss_null );
	gv_model_reload( m );
	s = gv_model_summary( m );
	T_ASSERT( 2 == s.pending && 0 == s.changed );
	T_ASSERT( -1 == gv_commit( m, lss_null, "아무것도 없음" ) && ENOENT == errno );
	gv_model_reload( m );
	T_ASSERT( 2 == gv_model_summary( m ).commits );					/// 커밋이 늘지 않았다
	ignore_free( ig );
	gv_model_close( m );
}

static void test_model_commit_flushes_watcher( void )
{
	lss_str		root = t_tmpdir( );
	gv_model*	m;
	mv_watcher*	w;
	mv_change*	ch;
	lss_u32		n;

	myvcs_init( root );
	m = gv_model_open( root, lss_true );
	w = watch_start( gv_model_repo( m ), lss_null );
	T_ASSERT( lss_null != w );
	t_write( t_join( root, "fast.c" ), "x" );
	usleep( 50 * 1000 );
	watch_handle_events( w, mv_now_ms( ) );							/// 디바운스 대기 중 (아직 스냅샷 없음)
	T_ASSERT( 1 == gv_commit( m, w, "빠른 커밋" ) );				/// 대기 중이던 변경이 들어가야 함
	gv_model_reload( m );
	T_ASSERT( 0 == gv_model_commit_files( m, 1, &ch, &n ) && 1 == n );
	T_ASSERT_STR( "fast.c", ch[ 0 ].path );
	log_changes_free( ch, n );
	watch_stop( w );
	gv_model_close( m );
}

static void test_model_restore_undo( void )
{
	lss_str		root;
	gv_model*	m = fixture( &root );
	lss_u32		backup = 0;
	lss_u32		n;

	T_ASSERT( 0 == gv_restore( m, "a.c", 1, &backup ) );				/// baseline v1 로
	T_ASSERT_STR( "v1\n", t_read( t_join( root, "a.c" ) ) );
	T_ASSERT( 0 == gv_restore( m, "a.c", backup, lss_null ) );		/// 실행 취소
	T_ASSERT_STR( "v2\n", t_read( t_join( root, "a.c" ) ) );
	T_ASSERT( 0 == gv_model_reload( m ) );
	gv_model_rows( m, &n );
	T_ASSERT( 6 == n );												/// 복원 행 2개 추가 (자기 쓰기 스냅샷 없음)
	gv_model_close( m );
}

static void test_model_lock_conflict( void )
{
	lss_str		root = t_tmpdir( );
	gv_model*	a;
	gv_model*	ro;
	lss_str		msg;

	myvcs_init( root );
	a = gv_model_open( root, lss_true );
	T_ASSERT( lss_null != a );
	T_ASSERT( lss_null == gv_model_open( root, lss_true ) && EWOULDBLOCK == errno );
	ro = gv_model_open( root, lss_false );							/// 읽기는 허용
	T_ASSERT( lss_null != ro );
	T_ASSERT( -1 == gv_commit( ro, lss_null, "x" ) );
	gv_model_close( ro );
	msg = gv_errno_message( EWOULDBLOCK );
	T_ASSERT_STR( "다른 myvcs가 이 저장소를 쓰고 있어요", msg );
	g_free( msg );
	gv_model_close( a );
}

static void test_format_relative( void )
{
	lss_i64	now = local_time( 2025, 11, 25, 15, 0 );
	lss_str	s;

	s = gv_format_relative( now - 30, now );						T_ASSERT_STR( "방금", s );				g_free( s );
	s = gv_format_relative( now + 5, now );							T_ASSERT_STR( "방금", s );				g_free( s );
	s = gv_format_relative( now - 8 * 60, now );					T_ASSERT_STR( "8분 전", s );			g_free( s );
	s = gv_format_relative( now - 3 * 3600, now );					T_ASSERT_STR( "3시간 전", s );			g_free( s );
	s = gv_format_relative( local_time( 2025, 11, 24, 9, 5 ), now );	T_ASSERT_STR( "어제 09:05", s );		g_free( s );
	s = gv_format_relative( local_time( 2025, 11, 3, 10, 0 ), now );	T_ASSERT_STR( "11월 3일", s );			g_free( s );
	s = gv_format_relative( local_time( 2024, 12, 31, 10, 0 ), now );	T_ASSERT_STR( "2024년 12월 31일", s );	g_free( s );
}

static void test_format_day_and_labels( void )
{
	lss_i64	now = local_time( 2025, 11, 25, 15, 0 );
	lss_str	s;

	s = gv_format_day( now - 3600, now );							T_ASSERT_STR( "오늘", s );				g_free( s );
	s = gv_format_day( local_time( 2025, 11, 24, 23, 0 ), now );	T_ASSERT_STR( "어제", s );				g_free( s );
	s = gv_format_day( local_time( 2025, 11, 3, 10, 0 ), now );		T_ASSERT_STR( "11월 3일 (월)", s );	g_free( s );
	T_ASSERT_STR( "자동 저장", gv_event_label( MV_EV_MODIFY ) );
	T_ASSERT_STR( "이름 변경", gv_event_label( MV_EV_RENAME ) );
	s = gv_format_moment( local_time( 2025, 11, 25, 14, 20 ), now );	T_ASSERT_STR( "오늘 14:20", s );		g_free( s );
	s = gv_format_moment( local_time( 2025, 11, 24, 9, 5 ), now );		T_ASSERT_STR( "어제 09:05", s );		g_free( s );
	s = gv_format_moment( local_time( 2025, 11, 3, 10, 0 ), now );		T_ASSERT_STR( "11월 3일 10:00", s );	g_free( s );
}

static void test_model_snapshot_lookup( void )
{
	lss_str				root;
	gv_model*			m = fixture( &root );
	const mv_snapshot*	s = gv_model_snapshot( m, 3 );

	T_ASSERT( lss_null != s && MV_EV_MODIFY == s->event );
	T_ASSERT_STR( "a.c", s->path );
	T_ASSERT( lss_null == gv_model_snapshot( m, 2 ) );					/// 커밋 레코드
	T_ASSERT( lss_null == gv_model_snapshot( m, 99 ) );
	T_ASSERT( lss_null == gv_model_snapshot( lss_null, 3 ) );
	gv_model_close( m );
}

/// 마지막 커밋 시점 버전: a.c 는 c1 에 든 seq3, 커밋 뒤에 생긴 b.c 는 없음
static void test_model_base_seq( void )
{
	lss_str		root;
	gv_model*	m = fixture( &root );
	mv_ignore*	ig = ignore_new( root );

	T_ASSERT( 3 == gv_model_base_seq( m, "a.c" ) );
	T_ASSERT( 0 == gv_model_base_seq( m, "b.c" ) );
	T_ASSERT( 0 == gv_model_base_seq( m, "nope.c" ) );
	/// 커밋 뒤에 a.c 를 고쳐도 기준은 그대로 seq3
	t_write( t_join( root, "a.c" ), "v3\n" );
	snapshot_path( gv_model_repo( m ), ig, "a.c", lss_false, lss_null );
	gv_model_reload( m );
	T_ASSERT( 3 == gv_model_base_seq( m, "a.c" ) );
	T_ASSERT_STR( "수정", gv_status_label( MV_CH_MODIFIED ) );
	T_ASSERT_STR( "이름 변경", gv_status_label( MV_CH_RENAMED ) );
	ignore_free( ig );
	gv_model_close( m );
}

void suite_model( void )
{
	T_RUN( test_model_open_missing );
	T_RUN( test_model_rows_order );
	T_RUN( test_model_offline_group );
	T_RUN( test_model_summary );
	T_RUN( test_model_commit_files );
	T_RUN( test_model_diff_snapshot );
	T_RUN( test_model_diff_rename );
	T_RUN( test_model_diff_hashes_and_disk );
	T_RUN( test_model_diff_binary );
	T_RUN( test_model_commit_rules );
	T_RUN( test_model_commit_net_zero );
	T_RUN( test_model_commit_flushes_watcher );
	T_RUN( test_model_restore_undo );
	T_RUN( test_model_snapshot_lookup );
	T_RUN( test_model_base_seq );
	T_RUN( test_model_lock_conflict );
	T_RUN( test_format_relative );
	T_RUN( test_format_day_and_labels );
}
