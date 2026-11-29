#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "t.h"

static void test_store_hash_known_value( void )
{
	lss_str d = t_tmpdir( ); lss_str p = t_join( d, "h.txt" );
	t_write( p, "hello\n" );
	lss_i8 hex[ 41 ];
	T_ASSERT( 0 == store_hash_file( p, hex ) );
	T_ASSERT_STR( "f572d396fae9206628714fb2ce00f72e94f2258f", hex );	/// sha1("hello\n")
}

static void test_store_put_dedup_and_read( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	t_write( t_join( root, "a.txt" ), "hello\n" );
	t_write( t_join( root, "b.txt" ), "hello\n" );
	lss_i8 h1[ 41 ], h2[ 41 ];
	T_ASSERT( 0 == store_put( r, t_join( root, "a.txt" ), h1 ) );
	T_ASSERT( 0 == store_put( r, t_join( root, "b.txt" ), h2 ) );
	T_ASSERT_STR( h1, h2 );
	T_ASSERT( 0 == access( t_join( root, ".myvcs/objects/f5/72d396fae9206628714fb2ce00f72e94f2258f" ), F_OK ) );
	lss_str buf; lss_u64 len;
	T_ASSERT( 0 == store_read( r, h1, &buf, &len ) );
	T_ASSERT( 6 == len && 0 == memcmp( buf, "hello\n", 6 ) );
	free( buf ); repo_close( r );
}

static void test_store_write_to_creates_dirs( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	t_write( t_join( root, "a.txt" ), "v1" );
	lss_i8 h[ 41 ]; store_put( r, t_join( root, "a.txt" ), h );
	T_ASSERT( 0 == store_write_to( r, h, t_join( root, "new/deep/a.txt" ) ) );
	T_ASSERT_STR( "v1", t_read( t_join( root, "new/deep/a.txt" ) ) );
	repo_close( r );
}

static void test_store_empty_file( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	t_write( t_join( root, "e" ), "" );
	lss_i8 h[ 41 ];
	T_ASSERT( 0 == store_put( r, t_join( root, "e" ), h ) );
	T_ASSERT_STR( "da39a3ee5e6b4b0d3255bfef95601890afd80709", h );
	repo_close( r );
}

void suite_store( void )
{
	T_RUN( test_store_hash_known_value );
	T_RUN( test_store_put_dedup_and_read );
	T_RUN( test_store_write_to_creates_dirs );
	T_RUN( test_store_empty_file );
}
