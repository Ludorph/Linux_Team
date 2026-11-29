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

/// ---- 읽기와 질의 ----

/// ""(기록 없음)와 "-"(삭제됨)는 둘 다 "없음"
static lss_bool log_hash_absent( lss_cstr h )
{
	return lss_null == h || '\0' == h[ 0 ] || 0 == strcmp( h, "-" );
}

/// 파싱한 레코드를 mv_entry 로 바꾼다. 문자열은 g_strdup 복사본이고 log_free 가 g_free 한다
static void log_entry_from_rec( const struct log_rec* rec, mv_entry* e )
{
	memset( e, 0, sizeof *e );
	if( 'S' == rec->kind )
	{
		e->kind = MV_ENTRY_SNAPSHOT;
		e->snap.seq = rec->seq;
		e->snap.time = rec->time;
		e->snap.event = rec->event;
		e->snap.path = g_strdup( rec->path );
		e->snap.old_path = lss_null != rec->old_path ? g_strdup( rec->old_path ) : lss_null;
		e->snap.restore_from = rec->restore_from;
		snprintf( e->snap.hash, sizeof e->snap.hash, "%s", rec->hash );
		return;
	}
	e->kind = MV_ENTRY_COMMIT;
	e->commit.seq = rec->seq;
	e->commit.time = rec->time;
	e->commit.id = rec->commit_id;
	e->commit.first_seq = rec->first_seq;
	e->commit.last_seq = rec->last_seq;
	e->commit.message = g_strdup( rec->message );
}

lss_i32 log_load( const myvcs_repo* repo, mv_log* out )
{
	char		path[ PATH_MAX ];
	lss_str		buf = lss_null;
	size_t		len = 0;
	lss_str		p;
	lss_str		end;
	lss_u32		cap = 0;
	int			n;

	do
	{
		if( lss_null != repo && lss_null != out )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	out->entries = lss_null;
	out->count = 0;

	n = snprintf( path, sizeof path, "%s/log", repo->dot_dir );
	if( 0 > n || (size_t)n >= sizeof path )
	{
		errno = ENAMETOOLONG;
		return -1;
	}
	if( -1 == log_read_all( path, &buf, &len ) )
		return ENOENT == errno ? 0 : -1;			/// log 가 없으면 빈 log

	p = buf;
	end = buf + len;
	while( p < end )
	{
		lss_str			nl = memchr( p, '\n', (size_t)( end - p ) );
		struct log_rec	rec;

		if( lss_null == nl )
			break;									/// 쓰다 만 마지막 줄은 무시
		*nl = '\0';
		if( 0 == log_parse_line( p, &rec ) )
		{
			if( out->count >= cap )
			{
				cap = 0 == cap ? 256 : cap * 2;
				out->entries = g_renew( mv_entry, out->entries, cap );
			}
			log_entry_from_rec( &rec, &out->entries[ out->count ] );
			out->count++;
		}
		p = nl + 1;
	}
	free( buf );
	return 0;
}

void log_free( mv_log* log )
{
	lss_u32 i;

	if( lss_null == log )
		return;
	for( i = 0; i < log->count; i++ )
	{
		mv_entry* e = &log->entries[ i ];

		if( MV_ENTRY_SNAPSHOT == e->kind )
		{
			g_free( e->snap.path );
			g_free( e->snap.old_path );
		}
		else
			g_free( e->commit.message );
	}
	g_free( log->entries );
	log->entries = lss_null;
	log->count = 0;
}

const mv_snapshot* log_find_snapshot( const mv_log* log, lss_u32 seq )
{
	lss_u32 lo = 0;
	lss_u32 hi;

	if( lss_null == log || 0 == log->count )
		return lss_null;
	hi = log->count;								/// entries 는 seq 오름차순. [lo, hi) 이분 탐색
	while( lo < hi )
	{
		lss_u32			mid = lo + ( hi - lo ) / 2;
		const mv_entry*	e = &log->entries[ mid ];
		lss_u32			s = MV_ENTRY_SNAPSHOT == e->kind ? e->snap.seq : e->commit.seq;

		if( s == seq )
			return MV_ENTRY_SNAPSHOT == e->kind ? &e->snap : lss_null;
		if( s < seq )
			lo = mid + 1;
		else
			hi = mid;
	}
	return lss_null;
}

lss_i32 log_prev_hash( const mv_log* log, lss_cstr path, lss_u32 before_seq, lss_str out_hex )
{
	lss_u32 i;

	do
	{
		if( lss_null != log && lss_null != path && lss_null != out_hex )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	out_hex[ 0 ] = '\0';
	for( i = 0; i < log->count; i++ )
	{
		const mv_entry* e = &log->entries[ i ];

		if( MV_ENTRY_SNAPSHOT != e->kind || e->snap.seq >= before_seq )
			continue;
		if( 0 == strcmp( e->snap.path, path ) )
			snprintf( out_hex, MV_HASH_LEN + 1, "%s", e->snap.hash );
		else if( MV_EV_RENAME == e->snap.event && 0 == strcmp( e->snap.old_path, path ) )
			snprintf( out_hex, MV_HASH_LEN + 1, "-" );		/// 이름이 바뀌어 사라진 경로
	}
	return 0;
}

/// 범위 시작 전 상태 테이블에서 path 의 해시를 out(41바이트)에 복사한다. 없음이면 ""
static void log_base_of( GHashTable* st, lss_cstr path, lss_str out )
{
	lss_cstr h = g_hash_table_lookup( st, path );

	if( log_hash_absent( h ) )
		out[ 0 ] = '\0';
	else
		snprintf( out, MV_HASH_LEN + 1, "%s", h );
}

static void log_change_clear( mv_change* ch )
{
	g_free( ch->path );
	g_free( ch->old_path );
	ch->path = lss_null;
	ch->old_path = lss_null;
}

static gint log_change_cmp( gconstpointer a, gconstpointer b )
{
	return strcmp( ( (const mv_change*)a )->path, ( (const mv_change*)b )->path );
}

/// seq 가 [first, last] 인 S 레코드를 경로별로 묶는다. 결과는 경로 오름차순이고 log_changes_free 로 해제
static lss_i32 log_group( const mv_log* log, lss_u32 first, lss_u32 last, mv_change** out, lss_u32* count )
{
	GHashTable*	before = g_hash_table_new_full( g_str_hash, g_str_equal, g_free, g_free );	/// 범위 시작 전 경로별 해시
	GHashTable*	table = g_hash_table_new( g_str_hash, g_str_equal );						/// 키는 mv_change.path
	GList*		vals;
	GList*		it;
	mv_change*	res;
	lss_u32		kept = 0;
	lss_u32		i;

	for( i = 0; i < log->count; i++ )
	{
		const mv_snapshot*	s;
		mv_change*			ch;

		if( MV_ENTRY_SNAPSHOT != log->entries[ i ].kind )
			continue;
		s = &log->entries[ i ].snap;
		if( s->seq < first )
		{
			if( MV_EV_RENAME == s->event )
				g_hash_table_remove( before, s->old_path );
			g_hash_table_replace( before, g_strdup( s->path ), g_strdup( s->hash ) );
			continue;
		}
		if( s->seq > last )
			continue;

		ch = g_hash_table_lookup( table, s->path );
		if( lss_null == ch )
		{
			ch = g_new0( mv_change, 1 );
			ch->path = g_strdup( s->path );
			log_base_of( before, s->path, ch->base_hash );
			g_hash_table_insert( table, ch->path, ch );
		}
		if( MV_EV_RENAME == s->event )
		{
			mv_change*	oc = g_hash_table_lookup( table, s->old_path );
			lss_str		orig;

			if( oc == ch )
				oc = lss_null;
			if( lss_null != oc )
			{
				/// 범위 안에서 이미 쓰인 old 경로. 그 기준 해시와 원래 이름을 물려받고 항목은 없앤다
				snprintf( ch->base_hash, sizeof ch->base_hash, "%s", oc->base_hash );
				orig = g_strdup( lss_null != oc->old_path ? oc->old_path : s->old_path );
				g_hash_table_remove( table, oc->path );
				log_change_clear( oc );
				g_free( oc );
			}
			else
			{
				log_base_of( before, s->old_path, ch->base_hash );
				orig = g_strdup( s->old_path );
			}
			g_free( ch->old_path );
			ch->old_path = orig;
			ch->status = MV_CH_RENAMED;
		}
		snprintf( ch->cur_hash, sizeof ch->cur_hash, "%s", s->hash );
		ch->snapshot_count++;
		ch->last_seq = s->seq;
	}

	vals = g_hash_table_get_values( table );
	res = g_new0( mv_change, g_hash_table_size( table ) + 1 );
	for( it = vals; lss_null != it; it = it->next )
	{
		mv_change*	ch = it->data;
		lss_bool	base_gone = log_hash_absent( ch->base_hash );
		lss_bool	cur_gone = log_hash_absent( ch->cur_hash );

		if( MV_CH_RENAMED != ch->status )
		{
			if( ( base_gone && cur_gone ) || ( !base_gone && !cur_gone && 0 == strcmp( ch->base_hash, ch->cur_hash ) ) )
			{
				log_change_clear( ch );				/// 달라진 게 없다
				g_free( ch );
				continue;
			}
			ch->status = base_gone ? MV_CH_ADDED : ( cur_gone ? MV_CH_DELETED : MV_CH_MODIFIED );
		}
		res[ kept++ ] = *ch;						/// 문자열 소유권이 res 로 넘어간다
		g_free( ch );
	}
	g_list_free( vals );
	g_hash_table_destroy( table );
	g_hash_table_destroy( before );

	if( 0 == kept )
	{
		g_free( res );
		res = lss_null;
	}
	else
		qsort( res, kept, sizeof *res, log_change_cmp );
	*out = res;
	*count = kept;
	return 0;
}

lss_i32 log_pending( const mv_log* log, mv_change** out, lss_u32* count )
{
	lss_u32 first = 1;
	lss_u32 i;

	do
	{
		if( lss_null != log && lss_null != out && lss_null != count )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	for( i = 0; i < log->count; i++ )
		if( MV_ENTRY_COMMIT == log->entries[ i ].kind )
			first = log->entries[ i ].commit.seq + 1;		/// 마지막 커밋 레코드 다음부터
	return log_group( log, first, 0xFFFFFFFFU, out, count );
}

lss_i32 log_commit_changes( const mv_log* log, lss_u32 commit_id, mv_change** out, lss_u32* count )
{
	lss_u32 i;

	do
	{
		if( lss_null != log && lss_null != out && lss_null != count )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	for( i = 0; i < log->count; i++ )
	{
		const mv_entry* e = &log->entries[ i ];

		if( MV_ENTRY_COMMIT == e->kind && e->commit.id == commit_id )
			return log_group( log, e->commit.first_seq, e->commit.last_seq, out, count );
	}
	errno = ENOENT;
	return -1;
}

void log_changes_free( mv_change* changes, lss_u32 count )
{
	lss_u32 i;

	if( lss_null == changes )
		return;
	for( i = 0; i < count; i++ )
		log_change_clear( &changes[ i ] );
	g_free( changes );
}
