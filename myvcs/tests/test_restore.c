#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "t.h"

static void test_restore_and_undo( void )
{
	lss_str root = t_tmpdir( ); t_write( t_join( root, "a.txt" ), "v1" );
	myvcs_init( root );													/// seq1 baseline v1, seq2 c0
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	t_write( t_join( root, "a.txt" ), "v2" );							/// 아직 스냅샷 없음
	lss_u32 backup = 0;
	T_ASSERT( 0 == restore_file( r, ig, "a.txt", 1, &backup ) );
	T_ASSERT_STR( "v1", t_read( t_join( root, "a.txt" ) ) );
	T_ASSERT( 3 == backup );											/// v2 가 먼저 기록됨
	T_ASSERT( 0 == restore_file( r, ig, "a.txt", backup, lss_null ) );	/// 실행 취소
	T_ASSERT_STR( "v2", t_read( t_join( root, "a.txt" ) ) );
	mv_snapshot s;
	T_ASSERT( 0 == snapshot_path( r, ig, "a.txt", lss_false, &s ) );		/// 자기 쓰기 = 변화 없음
	ignore_free( ig ); repo_close( r );
}

static void test_restore_into_deleted_dir( void )
{
	lss_str root = t_tmpdir( ); t_write( t_join( root, "d/e/f.txt" ), "keep" );
	myvcs_init( root );
	unlink( t_join( root, "d/e/f.txt" ) ); rmdir( t_join( root, "d/e" ) ); rmdir( t_join( root, "d" ) );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	lss_u32 backup;
	T_ASSERT( 0 == restore_file( r, ig, "d/e/f.txt", 1, &backup ) );
	T_ASSERT_STR( "keep", t_read( t_join( root, "d/e/f.txt" ) ) );
	T_ASSERT( 0 == restore_file( r, ig, "d/e/f.txt", backup, lss_null ) );	/// 실행 취소 = 다시 삭제
	T_ASSERT( 0 != access( t_join( root, "d/e/f.txt" ), F_OK ) );
	ignore_free( ig ); repo_close( r );
}

static void test_restore_wrong_path_rejected( void )
{
	lss_str root = t_tmpdir( ); t_write( t_join( root, "a" ), "1" ); t_write( t_join( root, "b" ), "2" );
	myvcs_init( root );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	lss_u32 backup;
	T_ASSERT( -1 == restore_file( r, ig, "b", 1, &backup ) && EINVAL == errno );	/// seq1 은 "a"
	ignore_free( ig ); repo_close( r );
}

static void test_restore_readonly_rejected( void )
{
	lss_str root = t_tmpdir( ); t_write( t_join( root, "a.txt" ), "v1" );
	myvcs_init( root );													/// seq1 baseline v1, seq2 c0
	t_write( t_join( root, "a.txt" ), "v2" );
	myvcs_repo* r = repo_open( root, lss_false ); mv_ignore* ig = ignore_new( root );
	lss_u32 backup = 0;
	T_ASSERT( -1 == restore_file( r, ig, "a.txt", 1, &backup ) && EROFS == errno );
	T_ASSERT_STR( "v2", t_read( t_join( root, "a.txt" ) ) );			/// 디스크는 그대로
	ignore_free( ig ); repo_close( r );
}

static void test_restore_refuses_oversize( void )
{
	lss_str root = t_tmpdir( ); t_write( t_join( root, "a.txt" ), "v1" );
	myvcs_init( root );													/// seq1 baseline v1, seq2 c0
	lss_i64 big = (lss_i64)11 * 1024 * 1024;							/// max_file_mb(10) 초과. 스냅샷이 남지 않는다
	lss_i32 fd = open( t_join( root, "a.txt" ), O_WRONLY );
	T_ASSERT( 0 <= fd );
	T_ASSERT( 0 == ftruncate( fd, (off_t)big ) );
	close( fd );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	lss_u32 backup = 0;
	T_ASSERT( -1 == restore_file( r, ig, "a.txt", 1, &backup ) && EFBIG == errno );
	struct stat st;
	T_ASSERT( 0 == stat( t_join( root, "a.txt" ), &st ) && big == (lss_i64)st.st_size );	/// 디스크는 그대로
	ignore_free( ig ); repo_close( r );
}

static void test_restore_after_rename( void )
{
	lss_str root = t_tmpdir( ); t_write( t_join( root, "old.c" ), "body" );
	myvcs_init( root );													/// seq1 baseline old.c, seq2 c0
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	char hash[ MV_HASH_LEN + 1 ];
	T_ASSERT( 0 == rename( t_join( root, "old.c" ), t_join( root, "new.c" ) ) );
	T_ASSERT( 0 == store_put( r, t_join( root, "new.c" ), hash ) );
	T_ASSERT( 3 == log_append_snapshot( r, MV_EV_RENAME, "new.c", "old.c", hash ) );	/// state 에서 old.c 가 빠진다
	T_ASSERT( -1 == log_state_seq( r, "old.c" ) );
	lss_u32 backup = 0;
	T_ASSERT( 0 == restore_file( r, ig, "old.c", 1, &backup ) );
	T_ASSERT_STR( "body", t_read( t_join( root, "old.c" ) ) );
	T_ASSERT( 4 == backup );											/// 없음을 기록한 삭제 스냅샷
	T_ASSERT( 0 == restore_file( r, ig, "old.c", backup, lss_null ) );	/// 실행 취소 = 다시 없앰
	T_ASSERT( 0 != access( t_join( root, "old.c" ), F_OK ) );
	T_ASSERT_STR( "body", t_read( t_join( root, "new.c" ) ) );
	ignore_free( ig ); repo_close( r );
}

void suite_restore( void )
{
	T_RUN( test_restore_and_undo );
	T_RUN( test_restore_into_deleted_dir );
	T_RUN( test_restore_wrong_path_rejected );
	T_RUN( test_restore_readonly_rejected );
	T_RUN( test_restore_refuses_oversize );
	T_RUN( test_restore_after_rename );
}
