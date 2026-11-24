#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "repo_internal.h"

#define LOG_MSG_MAX		8192
#define LOG_LINE_MAX	( PATH_MAX * 2 + LOG_MSG_MAX + 256 )

/// log 한 줄을 풀어 놓은 결과. 문자열 필드는 파싱한 줄 버퍼 안을 가리킨다
struct log_rec
{
	lss_i8		kind;			/// 'S' 또는 'C'
	lss_u32		seq;
	lss_i64		time;
	/// S
	mv_event	event;
	lss_cstr	old_path;		/// MV_EV_RENAME 만
	lss_u32		restore_from;	/// MV_EV_RESTORE 만
	lss_cstr	path;
	lss_cstr	hash;			/// 40자 또는 "-"
	/// C
	lss_u32		commit_id;
	lss_u32		first_seq;
	lss_u32		last_seq;
	lss_cstr	message;
};

/// 10진 숫자만 받는다(부호, 공백, 빈 문자열은 실패)
static lss_i32 log_parse_u32( lss_cstr s, lss_u32* out )
{
	lss_ulong	v;
	lss_str		end;

	if( !isdigit( (unsigned char)s[ 0 ] ) )
		return -1;
	errno = 0;
	v = strtoul( s, &end, 10 );
	if( 0 != errno || '\0' != *end || v > 0xFFFFFFFFUL )
		return -1;
	*out = (lss_u32)v;
	return 0;
}

/// 줄 하나(개행 없음)를 필드로 나눈다. 줄 버퍼의 탭을 NUL 로 바꾸므로 line 은 수정 가능해야 한다.
/// 성공 0, 형식이 틀리면 -1
static lss_i32 log_parse_line( lss_str line, struct log_rec* out )
{
	lss_str		f[ 6 ];
	lss_str		p = line;
	lss_u32		tmp;
	lss_str		dots;
	lss_u32		i;

	memset( out, 0, sizeof *out );
	for( i = 0; i < 5; i++ )
	{
		lss_str tab = strchr( p, '\t' );

		if( lss_null == tab )
			return -1;
		*tab = '\0';
		f[ i ] = p;
		p = tab + 1;
	}
	f[ 5 ] = p;

	if( '\0' != f[ 0 ][ 1 ] )
		return -1;
	out->kind = f[ 0 ][ 0 ];
	if( -1 == log_parse_u32( f[ 1 ], &out->seq ) || 0 == out->seq )
		return -1;
	if( -1 == log_parse_u32( f[ 2 ], &tmp ) )		/// 시간은 32비트 범위 안이면 충분하다
		return -1;
	out->time = (lss_i64)tmp;

	if( 'S' == out->kind )
	{
		lss_cstr ev = f[ 3 ];

		if( 0 == strcmp( ev, "baseline" ) )			out->event = MV_EV_BASELINE;
		else if( 0 == strcmp( ev, "create" ) )		out->event = MV_EV_CREATE;
		else if( 0 == strcmp( ev, "modify" ) )		out->event = MV_EV_MODIFY;
		else if( 0 == strcmp( ev, "delete" ) )		out->event = MV_EV_DELETE;
		else if( 0 == strncmp( ev, "rename:", 7 ) && '\0' != ev[ 7 ] )
		{
			out->event = MV_EV_RENAME;
			out->old_path = ev + 7;
		}
		else if( 0 == strncmp( ev, "restore:", 8 ) && 0 == log_parse_u32( ev + 8, &out->restore_from ) )
			out->event = MV_EV_RESTORE;
		else
			return -1;
		if( '\0' == f[ 4 ][ 0 ] )
			return -1;
		if( !( '-' == f[ 5 ][ 0 ] && '\0' == f[ 5 ][ 1 ] ) && MV_HASH_LEN != strlen( f[ 5 ] ) )
			return -1;
		out->path = f[ 4 ];
		out->hash = f[ 5 ];
		return 0;
	}
	if( 'C' == out->kind )
	{
		if( 'c' != f[ 3 ][ 0 ] || -1 == log_parse_u32( f[ 3 ] + 1, &out->commit_id ) )
			return -1;
		dots = strstr( f[ 4 ], ".." );
		if( lss_null == dots )
			return -1;
		*dots = '\0';
		if( -1 == log_parse_u32( f[ 4 ], &out->first_seq ) || -1 == log_parse_u32( dots + 2, &out->last_seq ) )
			return -1;
		out->message = f[ 5 ];
		return 0;
	}
	return -1;
}

/// state 에 path 의 해시와 seq 를 기록한다
static void log_state_set( myvcs_repo* repo, lss_cstr path, lss_cstr hash, lss_u32 seq )
{
	struct mv_state* st = g_hash_table_lookup( repo->state, path );

	if( lss_null == st )
	{
		st = g_new0( struct mv_state, 1 );
		g_hash_table_insert( repo->state, g_strdup( path ), st );
	}
	snprintf( st->hash, sizeof st->hash, "%s", hash );
	st->seq = seq;
}

/// 파싱된 레코드를 state 와 카운터에 반영한다
static void log_apply( myvcs_repo* repo, const struct log_rec* rec )
{
	if( 'S' == rec->kind )
	{
		if( MV_EV_RENAME == rec->event )
			g_hash_table_remove( repo->state, rec->old_path );
		log_state_set( repo, rec->path, rec->hash, rec->seq );
	}
	else
	{
		if( rec->commit_id >= repo->next_commit_id )
			repo->next_commit_id = rec->commit_id + 1;
		repo->last_commit_last_seq = rec->seq;		/// 커밋 자신의 seq. 다음 범위는 그 뒤부터 시작한다
	}
	if( rec->seq >= repo->next_seq )
		repo->next_seq = rec->seq + 1;
}

/// path 의 내용을 전부 읽는다. 성공 0 (*out 은 NUL 로 끝나는 malloc 버퍼), 실패 -1 (errno 유지)
static lss_i32 log_read_all( lss_cstr path, lss_str* out, size_t* out_len )
{
	lss_i32	fd = open( path, O_RDONLY );
	lss_str	buf = lss_null;
	size_t	len = 0;
	size_t	cap = 0;

	if( -1 == fd )
		return -1;
	for( ;; )
	{
		ssize_t n;

		if( len + 1 >= cap )
		{
			size_t	new_cap = 0 == cap ? 65536 : cap * 2;
			lss_str grown = realloc( buf, new_cap );

			if( lss_null == grown )
			{
				free( buf );
				close( fd );
				errno = ENOMEM;
				return -1;
			}
			buf = grown;
			cap = new_cap;
		}
		n = read( fd, buf + len, cap - len - 1 );
		if( -1 == n )
		{
			lss_i32 saved = errno;

			free( buf );
			close( fd );
			errno = saved;
			return -1;
		}
		if( 0 == n )
			break;
		len += (size_t)n;
	}
	close( fd );
	buf[ len ] = '\0';
	*out = buf;
	*out_len = len;
	return 0;
}

lss_i32 log_rebuild_state( myvcs_repo* repo )
{
	char		path[ PATH_MAX ];
	lss_str		buf = lss_null;
	size_t		len = 0;
	lss_str		p;
	lss_str		end;
	int			n;

	g_hash_table_remove_all( repo->state );
	repo->next_seq = 1;
	repo->next_commit_id = 0;
	repo->last_commit_last_seq = 0;

	n = snprintf( path, sizeof path, "%s/log", repo->dot_dir );
	if( 0 > n || (size_t)n >= sizeof path )
	{
		errno = ENAMETOOLONG;
		return -1;
	}
	if( -1 == log_read_all( path, &buf, &len ) )
		return ENOENT == errno ? 0 : -1;		/// log 가 없으면 빈 log 로 본다

	p = buf;
	end = buf + len;
	while( p < end )
	{
		lss_str			nl = memchr( p, '\n', (size_t)( end - p ) );
		struct log_rec	rec;

		if( lss_null == nl )
			break;								/// 개행이 없는 마지막 조각(쓰다 만 줄)은 무시
		*nl = '\0';
		if( 0 == log_parse_line( p, &rec ) )
			log_apply( repo, &rec );
		p = nl + 1;
	}
	free( buf );
	return 0;
}

/// src 를 dst 로 복사하면서 \t \n \r 를 공백으로 바꾼다. 공간이 모자라면 -1, errno = ENAMETOOLONG
static lss_i32 log_clean( lss_str dst, size_t size, lss_cstr src )
{
	size_t i;

	for( i = 0; '\0' != src[ i ]; i++ )
	{
		if( i + 1 >= size )
		{
			errno = ENAMETOOLONG;
			return -1;
		}
		dst[ i ] = ( '\t' == src[ i ] || '\n' == src[ i ] || '\r' == src[ i ] ) ? ' ' : src[ i ];
	}
	dst[ i ] = '\0';
	return 0;
}

/// log 파일 끝에 line(len 바이트, 개행 포함)을 write() 한 번으로 붙인다
static lss_i32 log_write_line( const myvcs_repo* repo, lss_cstr line, size_t len )
{
	char	path[ PATH_MAX ];
	lss_i32	fd;
	ssize_t	n;
	lss_i32	saved;
	int		pn = snprintf( path, sizeof path, "%s/log", repo->dot_dir );

	if( 0 > pn || (size_t)pn >= sizeof path )
	{
		errno = ENAMETOOLONG;
		return -1;
	}
	fd = open( path, O_WRONLY | O_APPEND );
	if( -1 == fd )
		return -1;
	n = write( fd, line, len );
	saved = errno;
	close( fd );
	if( (ssize_t)len != n )
	{
		errno = -1 == n ? saved : EIO;
		return -1;
	}
	return 0;
}

/// 완성된 줄을 검증(파싱)하고 쓰고 state 에 반영한다. line 은 개행으로 끝나야 한다
static lss_i32 log_commit_line( myvcs_repo* repo, lss_cstr line, size_t len )
{
	char			copy[ LOG_LINE_MAX ];
	struct log_rec	rec;

	memcpy( copy, line, len );
	copy[ len - 1 ] = '\0';						/// 개행 제거
	if( -1 == log_parse_line( copy, &rec ) )
	{
		errno = EINVAL;
		return -1;
	}
	if( -1 == log_write_line( repo, line, len ) )
		return -1;
	log_apply( repo, &rec );
	return 0;
}

lss_i32 log_append_snapshot( myvcs_repo* repo, mv_event ev, lss_cstr path, lss_cstr aux, lss_cstr hash )
{
	char		cpath[ PATH_MAX ];
	char		caux[ PATH_MAX ];
	char		event[ PATH_MAX + 16 ];
	char		line[ LOG_LINE_MAX ];
	lss_u32		seq;
	int			n;

	do
	{
		if( lss_null != repo && 0 <= repo->lock_fd && lss_null != path && '\0' != path[ 0 ] && lss_null != hash )
			break;
		errno = ( lss_null != repo && repo->lock_fd < 0 ) ? EROFS : EINVAL;
		return -1;
	} while( lss_false );

	if( -1 == log_clean( cpath, sizeof cpath, path ) )
		return -1;
	switch( ev )
	{
	case MV_EV_BASELINE:	snprintf( event, sizeof event, "baseline" );	break;
	case MV_EV_CREATE:		snprintf( event, sizeof event, "create" );		break;
	case MV_EV_MODIFY:		snprintf( event, sizeof event, "modify" );		break;
	case MV_EV_DELETE:		snprintf( event, sizeof event, "delete" );		break;
	case MV_EV_RENAME:
	case MV_EV_RESTORE:
		if( lss_null == aux )
		{
			errno = EINVAL;
			return -1;
		}
		if( -1 == log_clean( caux, sizeof caux, aux ) )
			return -1;
		snprintf( event, sizeof event, MV_EV_RENAME == ev ? "rename:%s" : "restore:%s", caux );
		break;
	default:
		errno = EINVAL;
		return -1;
	}

	seq = repo->next_seq;
	n = snprintf( line, sizeof line, "S\t%u\t%lld\t%s\t%s\t%s\n",
		(unsigned)seq, (long long)time( lss_null ), event, cpath, hash );
	if( 0 > n || (size_t)n >= sizeof line )
	{
		errno = ENAMETOOLONG;
		return -1;
	}
	if( -1 == log_commit_line( repo, line, (size_t)n ) )
		return -1;
	return (lss_i32)seq;
}

lss_i32 log_append_commit( myvcs_repo* repo, lss_cstr message, lss_bool allow_empty )
{
	char		cmsg[ LOG_MSG_MAX ];
	char		line[ LOG_LINE_MAX ];
	lss_u32		first;
	lss_u32		last;
	lss_u32		seq;
	lss_u32		id;
	int			n;

	do
	{
		if( lss_null != repo && 0 <= repo->lock_fd && lss_null != message )
			break;
		errno = ( lss_null != repo && repo->lock_fd < 0 ) ? EROFS : EINVAL;
		return -1;
	} while( lss_false );

	first = repo->last_commit_last_seq + 1;
	last = repo->next_seq - 1;					/// 지금까지 가장 큰 seq
	if( first > last && lss_false == allow_empty )
	{
		errno = ENOENT;
		return -1;
	}
	if( -1 == log_clean( cmsg, sizeof cmsg, message ) )
		return -1;

	seq = repo->next_seq;
	id = repo->next_commit_id;
	n = snprintf( line, sizeof line, "C\t%u\t%lld\tc%u\t%u..%u\t%s\n",
		(unsigned)seq, (long long)time( lss_null ), (unsigned)id, (unsigned)first, (unsigned)last, cmsg );
	if( 0 > n || (size_t)n >= sizeof line )
	{
		errno = ENAMETOOLONG;
		return -1;
	}
	if( -1 == log_commit_line( repo, line, (size_t)n ) )
		return -1;
	return (lss_i32)id;
}

lss_cstr log_state_hash( const myvcs_repo* repo, lss_cstr path )
{
	const struct mv_state* st;

	if( lss_null == repo || lss_null == path )
		return lss_null;
	st = g_hash_table_lookup( repo->state, path );
	if( lss_null == st || 0 == strcmp( st->hash, "-" ) )
		return lss_null;
	return st->hash;
}

lss_i32 log_state_seq( const myvcs_repo* repo, lss_cstr path )
{
	const struct mv_state* st;

	if( lss_null == repo || lss_null == path )
		return -1;
	st = g_hash_table_lookup( repo->state, path );
	return lss_null == st ? -1 : (lss_i32)st->seq;
}

static gint log_path_cmp( gconstpointer a, gconstpointer b )
{
	return strcmp( (lss_cstr)a, (lss_cstr)b );
}

void log_state_foreach( const myvcs_repo* repo, lss_cstr prefix,
	void ( *fn )( lss_cstr path, lss_cstr hash, lss_ptr ud ), lss_ptr ud )
{
	GList*	keys;
	GList*	it;
	size_t	plen;

	if( lss_null == repo || lss_null == fn )
		return;
	plen = lss_null == prefix ? 0 : strlen( prefix );
	keys = g_list_sort( g_hash_table_get_keys( repo->state ), log_path_cmp );		/// 경로 순서로 호출
	for( it = keys; lss_null != it; it = it->next )
	{
		lss_cstr				path = it->data;
		const struct mv_state*	st = g_hash_table_lookup( repo->state, path );

		if( lss_null == st || 0 == strcmp( st->hash, "-" ) )
			continue;
		if( 0 < plen && !( 0 == strncmp( path, prefix, plen ) && '/' == path[ plen ] ) )
			continue;
		fn( path, st->hash, ud );
	}
	g_list_free( keys );
}
