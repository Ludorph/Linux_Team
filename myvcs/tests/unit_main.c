#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "t.h"

int t_fail = 0;
int t_total = 0;

/// 스위트 레지스트리. 각 Task 가 자기 스위트 파일을 만들 때 아래에 한 줄씩 추가한다
///   extern void suite_xxx( void );  +  { "xxx", suite_xxx },
typedef struct t_suite
{
	lss_cstr	name;
	void		( *fn )( void );
} t_suite;

extern void suite_ignore( void );
extern void suite_repo_log( void );
extern void suite_store( void );
extern void suite_query( void );
extern void suite_snapshot( void );
extern void suite_diff( void );
extern void suite_restore( void );
extern void suite_watch( void );
extern void suite_model( void );
extern void suite_recent( void );

static const t_suite g_suites[] =
{
	{ "ignore", suite_ignore },
	{ "repo_log", suite_repo_log },
	{ "store", suite_store },
	{ "query", suite_query },
	{ "snapshot", suite_snapshot },
	{ "diff", suite_diff },
	{ "restore", suite_restore },
	{ "watch", suite_watch },
	{ "model", suite_model },
	{ "recent", suite_recent },
	{ lss_null, lss_null }		/// 끝 표시. 비어 있는 배열은 C 에서 쓸 수 없어서 둔다
};

lss_str t_tmpdir( void )
{
	char tmpl[] = "/tmp/mvtest-XXXXXX";

	if( lss_null == mkdtemp( tmpl ) )
	{
		perror( "mkdtemp" );
		exit( 2 );
	}
	return strdup( tmpl );
}

/// 경로의 부모 디렉토리들을 mkdir -p 처럼 만든다
static void t_mkparents( lss_cstr path )
{
	char	buf[ 4096 ];
	size_t	len = strlen( path );
	size_t	i;

	if( len >= sizeof( buf ) )
	{
		fprintf( stderr, "t_write: path too long\n" );
		exit( 2 );
	}
	memcpy( buf, path, len + 1 );
	for( i = 1; i < len; i++ )
	{
		if( '/' == buf[ i ] )
		{
			buf[ i ] = '\0';
			if( -1 == mkdir( buf, 0755 ) && EEXIST != errno )
			{
				perror( "mkdir" );
				exit( 2 );
			}
			buf[ i ] = '/';
		}
	}
}

void t_write( lss_cstr path, lss_cstr text )
{
	FILE* fp;

	t_mkparents( path );
	fp = fopen( path, "wb" );
	if( lss_null == fp )
	{
		perror( "t_write fopen" );
		exit( 2 );
	}
	fwrite( text, 1, strlen( text ), fp );
	fclose( fp );
}

lss_str t_read( lss_cstr path )
{
	FILE*	fp = fopen( path, "rb" );
	lss_str	buf;
	long	size;

	if( lss_null == fp )
		return lss_null;
	fseek( fp, 0, SEEK_END );
	size = ftell( fp );
	fseek( fp, 0, SEEK_SET );
	if( size < 0 )
	{
		fclose( fp );
		return lss_null;
	}
	buf = malloc( (size_t)size + 1 );
	if( lss_null == buf )
	{
		fclose( fp );
		return lss_null;
	}
	if( (size_t)size != fread( buf, 1, (size_t)size, fp ) )
	{
		free( buf );
		fclose( fp );
		return lss_null;
	}
	buf[ size ] = '\0';
	fclose( fp );
	return buf;
}

lss_str t_join( lss_cstr a, lss_cstr b )
{
	size_t	la = strlen( a );
	size_t	lb = strlen( b );
	lss_str	out = malloc( la + lb + 2 );

	if( lss_null == out )
		return lss_null;
	memcpy( out, a, la );
	out[ la ] = '/';
	memcpy( out + la + 1, b, lb + 1 );
	return out;
}

int main( int argc, char** argv )
{
	const t_suite*	s;
	lss_bool		found = lss_false;

	for( s = g_suites; lss_null != s->name; s++ )
	{
		if( 2 <= argc && 0 != strcmp( argv[ 1 ], s->name ) )
			continue;
		found = lss_true;
		s->fn();
	}
	if( 2 <= argc && lss_false == found )
	{
		fprintf( stderr, "unknown suite: %s\n", argv[ 1 ] );
		return 2;
	}
	printf( "%d tests, %d failed\n", t_total, t_fail );
	return 0 == t_fail ? 0 : 1;
}
