#include <stdlib.h>

#include "t.h"

static void test_ignore_builtin( void )
{
	lss_str root = t_tmpdir( );
	mv_ignore* ig = ignore_new( root );
	T_ASSERT( lss_true  == ignore_match( ig, ".myvcs" ) );
	T_ASSERT( lss_true  == ignore_match( ig, ".myvcs/log" ) );
	T_ASSERT( lss_true  == ignore_match( ig, "src/.main.c.swp" ) );
	T_ASSERT( lss_true  == ignore_match( ig, "main.c~" ) );
	T_ASSERT( lss_true  == ignore_match( ig, "4913" ) );
	T_ASSERT( lss_true  == ignore_match( ig, ".goutputstream-AB12" ) );
	T_ASSERT( lss_true  == ignore_match( ig, "dir/.myvcs-tmp-x1" ) );
	T_ASSERT( lss_false == ignore_match( ig, "main.c" ) );
	T_ASSERT( lss_false == ignore_match( ig, "src/watch.c" ) );
	ignore_free( ig );
	free( root );
}

static void test_ignore_user_file( void )
{
	lss_str root = t_tmpdir( );
	lss_str file = t_join( root, ".myvcsignore" );
	t_write( file, "# comment\nbuild\n*.o\n" );
	mv_ignore* ig = ignore_new( root );
	T_ASSERT( lss_true  == ignore_match( ig, "build/out.txt" ) );
	T_ASSERT( lss_true  == ignore_match( ig, "core/repo.o" ) );
	T_ASSERT( lss_false == ignore_match( ig, "# comment" ) );
	T_ASSERT( lss_false == ignore_match( ig, "core/repo.c" ) );
	ignore_free( ig );
	free( file );
	free( root );
}

void suite_ignore( void )
{
	T_RUN( test_ignore_builtin );
	T_RUN( test_ignore_user_file );
}
