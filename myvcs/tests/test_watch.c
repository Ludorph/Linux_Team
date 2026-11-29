#include <poll.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "t.h"

typedef struct { lss_u32 n; mv_event last; } t_seen;
static void on_snap( const mv_snapshot* s, lss_ptr ud ) { t_seen* t = ud; t->n++; t->last = s->event; }

static void pump( mv_watcher* w, lss_i32 ms )			/// ms 동안 poll + handle + flush
{
	lss_i64 end = mv_now_ms( ) + ms;
	while( mv_now_ms( ) < end )
	{
		struct pollfd p = { watch_fd( w ), POLLIN, 0 };
		lss_i32 to = watch_timeout_ms( w, mv_now_ms( ) );
		poll( &p, 1, ( -1 == to || to > 50 ) ? 50 : to );
		watch_handle_events( w, mv_now_ms( ) );
		watch_flush( w, mv_now_ms( ) );
	}
}

static mv_watcher* setup( lss_str* root, myvcs_repo** r, t_seen* seen )
{
	*root = t_tmpdir( ); myvcs_init( *root );
	*r = repo_open( *root, lss_true );
	static mv_callbacks cb; cb.on_snapshot = on_snap; cb.on_error = lss_null; cb.ud = seen;
	return watch_start( *r, &cb );
}

static void test_watch_debounce_single_snapshot( void )
{
	lss_str root; myvcs_repo* r; t_seen s = { 0 };
	mv_watcher* w = setup( &root, &r, &s );
	for( lss_i32 i = 0; i < 5; i++ ) t_write( t_join( root, "a.txt" ), i % 2 ? "x" : "y" );
	pump( w, 700 );
	T_ASSERT( 1 == s.n && MV_EV_CREATE == s.last );
	watch_stop( w ); repo_close( r );
}

static void test_watch_new_subdir_is_watched( void )
{
	lss_str root; myvcs_repo* r; t_seen s = { 0 };
	mv_watcher* w = setup( &root, &r, &s );
	mkdir( t_join( root, "sub" ), 0755 ); pump( w, 100 );
	t_write( t_join( root, "sub/deep.c" ), "1" ); pump( w, 600 );
	T_ASSERT( 1 == s.n );
	T_ASSERT( 2 == watch_dir_count( w ) );
	watch_stop( w ); repo_close( r );
}

static void test_watch_rename_pairs( void )
{
	lss_str root; myvcs_repo* r; t_seen s = { 0 };
	mv_watcher* w = setup( &root, &r, &s );
	t_write( t_join( root, "old.c" ), "body" ); pump( w, 600 ); s.n = 0;
	rename( t_join( root, "old.c" ), t_join( root, "new.c" ) ); pump( w, 600 );
	T_ASSERT( 1 == s.n && MV_EV_RENAME == s.last );
	T_ASSERT( lss_null == log_state_hash( r, "old.c" ) );
	watch_stop( w ); repo_close( r );
}

static void test_watch_vim_style_save( void )
{
	lss_str root; myvcs_repo* r; t_seen s = { 0 };
	mv_watcher* w = setup( &root, &r, &s );
	t_write( t_join( root, "f.c" ), "v1" ); pump( w, 600 ); s.n = 0;
	t_write( t_join( root, "4913" ), "" ); unlink( t_join( root, "4913" ) );
	rename( t_join( root, "f.c" ), t_join( root, "f.c~" ) );
	t_write( t_join( root, "f.c" ), "v2" );
	unlink( t_join( root, "f.c~" ) );
	pump( w, 700 );
	T_ASSERT( 1 == s.n && MV_EV_MODIFY == s.last );
	watch_stop( w ); repo_close( r );
}

static void test_watch_subdir_delete_records_files( void )
{
	lss_str root; myvcs_repo* r; t_seen s = { 0 };
	mv_watcher* w = setup( &root, &r, &s );
	t_write( t_join( root, "d/a" ), "1" ); t_write( t_join( root, "d/b" ), "2" ); pump( w, 600 ); s.n = 0;
	unlink( t_join( root, "d/a" ) ); unlink( t_join( root, "d/b" ) ); rmdir( t_join( root, "d" ) );
	pump( w, 700 );
	T_ASSERT( 2 == s.n && MV_EV_DELETE == s.last );
	watch_stop( w ); repo_close( r );
}

static void test_watch_ignores_repo_dir( void )
{
	lss_str root; myvcs_repo* r; t_seen s = { 0 };
	mv_watcher* w = setup( &root, &r, &s );
	t_write( t_join( root, ".a.swp" ), "x" ); pump( w, 600 );
	T_ASSERT( 0 == s.n );
	watch_stop( w ); repo_close( r );
}

void suite_watch( void )
{
	T_RUN( test_watch_debounce_single_snapshot );
	T_RUN( test_watch_new_subdir_is_watched );
	T_RUN( test_watch_rename_pairs );
	T_RUN( test_watch_vim_style_save );
	T_RUN( test_watch_subdir_delete_records_files );
	T_RUN( test_watch_ignores_repo_dir );
}
