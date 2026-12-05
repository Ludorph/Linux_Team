#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <glib.h>

#include "repo_internal.h"

#define WATCH_MASK		( IN_CLOSE_WRITE | IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO \
						| IN_DELETE_SELF | IN_ATTRIB | IN_ONLYDIR | IN_DONT_FOLLOW )
#define WATCH_RING		16U

/// 짝을 기다리는 파일 MOVED_FROM 하나
struct watch_move
{
	lss_u32		cookie;
	lss_str		from;				/// g_strdup. 빈 칸이면 lss_null
	lss_i64		time;				/// 받은 시각(ms)
};

struct mv_watcher
{
	myvcs_repo*			repo;
	mv_ignore*			ig;
	mv_callbacks		cb;					/// 호출자 구조체의 복사본
	lss_i32				fd;					/// inotify fd, 없으면 -1
	GHashTable*			wds;				/// 키: GINT_TO_POINTER( wd ), 값: 상대 디렉토리( g_strdup, 루트는 "" )
	GHashTable*			pending;			/// 키: 상대 경로( g_strdup ), 값: 마감 ms( g_new lss_i64 )
	struct watch_move	ring[ WATCH_RING ];
	lss_u32				ring_next;
};

lss_i64 mv_now_ms( void )
{
	struct timespec ts;

	clock_gettime( CLOCK_MONOTONIC, &ts );
	return (lss_i64)ts.tv_sec * 1000 + (lss_i64)( ts.tv_nsec / 1000000 );
}

/// on_error 가 있으면 "<msg>: <rel>" 을 넘긴다. errno 는 건드리지 않는다
static void watch_report( const mv_watcher* w, lss_cstr msg, lss_cstr rel )
{
	char	text[ PATH_MAX + 128 ];
	lss_i32	saved = errno;

	if( lss_null != w->cb.on_error )
	{
		snprintf( text, sizeof text, "%s: %s", msg, ( lss_null == rel || '\0' == rel[ 0 ] ) ? "." : rel );
		w->cb.on_error( text, w->cb.ud );
	}
	errno = saved;
}

static lss_bool watch_ignored( const mv_watcher* w, lss_cstr rel )
{
	return lss_true == ignore_match( w->ig, rel ) ? lss_true : lss_false;
}

/// rel 을 대기 목록에 넣거나 마감을 now + debounce 로 다시 잡는다
static void watch_enqueue( mv_watcher* w, lss_cstr rel, lss_i64 now_ms )
{
	lss_i64* deadline = g_hash_table_lookup( w->pending, rel );

	if( lss_null == deadline )
	{
		deadline = g_new( lss_i64, 1 );
		g_hash_table_insert( w->pending, g_strdup( rel ), deadline );
	}
	*deadline = now_ms + (lss_i64)repo_debounce_ms( w->repo );
}

/// path 가 prefix 자신이거나 prefix/ 아래인지
static lss_bool watch_under( lss_cstr path, lss_cstr prefix )
{
	size_t plen = strlen( prefix );

	if( 0 != strncmp( path, prefix, plen ) )
		return lss_false;
	return ( '\0' == path[ plen ] || '/' == path[ plen ] ) ? lss_true : lss_false;
}

/// ---- 재귀 watch ----

/// rel 디렉토리(루트는 "")와 그 아래 디렉토리 전부에 watch 를 건다. enqueue 면 안의 일반 파일을 대기 목록에 넣는다.
/// 반환: rel 자신에 watch 를 걸었으면 0, 못 걸었으면 -1 (errno 유지). 하위 디렉토리 실패는 건너뛴다
static lss_i32 watch_add_tree( mv_watcher* w, lss_cstr rel, lss_bool enqueue, lss_i64 now_ms )
{
	char			dir_abs[ PATH_MAX ];
	DIR*			dp;
	struct dirent*	de;
	GPtrArray*		subdirs;
	lss_i32			wd;
	guint			i;

	if( '\0' == rel[ 0 ] )
		snprintf( dir_abs, sizeof dir_abs, "%s", repo_root( w->repo ) );
	else if( -1 == repo_abs_path( w->repo, rel, dir_abs, sizeof dir_abs ) )
		return -1;

	wd = inotify_add_watch( w->fd, dir_abs, WATCH_MASK );
	if( -1 == wd )
	{
		if( ENOSPC == errno )
			watch_report( w, "감시할 수 있는 폴더 수를 넘었어요", rel );
		return -1;										/// ENOENT 등(이미 사라진 폴더)은 조용히 건너뛴다
	}
	g_hash_table_replace( w->wds, GINT_TO_POINTER( wd ), g_strdup( rel ) );

	dp = opendir( dir_abs );
	if( lss_null == dp )
		return 0;
	subdirs = g_ptr_array_new_with_free_func( g_free );
	while( lss_null != ( de = readdir( dp ) ) )
	{
		char		child[ PATH_MAX ];
		char		child_abs[ PATH_MAX ];
		struct stat	st;
		int			n;

		if( 0 == strcmp( de->d_name, "." ) || 0 == strcmp( de->d_name, ".." ) )
			continue;
		n = '\0' == rel[ 0 ] ? snprintf( child, sizeof child, "%s", de->d_name )
			: snprintf( child, sizeof child, "%s/%s", rel, de->d_name );
		if( 0 > n || (size_t)n >= sizeof child )
			continue;
		if( lss_true == watch_ignored( w, child ) )
			continue;									/// .myvcs 등
		if( -1 == repo_abs_path( w->repo, child, child_abs, sizeof child_abs ) || -1 == lstat( child_abs, &st ) )
			continue;
		if( S_ISDIR( st.st_mode ) )						/// lstat 이므로 심볼릭 링크는 여기 오지 않는다
			g_ptr_array_add( subdirs, g_strdup( child ) );
		else if( S_ISREG( st.st_mode ) && lss_true == enqueue )
			watch_enqueue( w, child, now_ms );
	}
	closedir( dp );										/// 하위로 내려가기 전에 닫아 fd 를 깊이만큼 쌓지 않는다

	for( i = 0; i < subdirs->len; i++ )
		watch_add_tree( w, g_ptr_array_index( subdirs, i ), enqueue, now_ms );
	g_ptr_array_free( subdirs, TRUE );
	return 0;
}

/// rel 과 그 아래 디렉토리의 watch 를 뗀다(저장소 밖으로 나간 디렉토리). 순회 중에는 wd 만 모은다
static void watch_drop_subtree( mv_watcher* w, lss_cstr rel )
{
	GArray*			gone = g_array_new( FALSE, FALSE, sizeof( lss_i32 ) );
	GHashTableIter	it;
	gpointer		key;
	gpointer		val;
	guint			i;

	g_hash_table_iter_init( &it, w->wds );
	while( g_hash_table_iter_next( &it, &key, &val ) )
	{
		lss_i32 wd = GPOINTER_TO_INT( key );

		if( lss_true == watch_under( (lss_cstr)val, rel ) )
			g_array_append_val( gone, wd );
	}
	for( i = 0; i < gone->len; i++ )
	{
		lss_i32 wd = g_array_index( gone, lss_i32, i );

		inotify_rm_watch( w->fd, wd );					/// 뒤따르는 IN_IGNORED 는 표에 없으니 무시된다
		g_hash_table_remove( w->wds, GINT_TO_POINTER( wd ) );
	}
	g_array_free( gone, TRUE );
}

/// log_state_foreach 콜백. 상태 테이블 순회 중이므로 경로만 모은다
static void watch_collect( lss_cstr path, lss_cstr hash, lss_ptr ud )
{
	( void )hash;
	g_ptr_array_add( (GPtrArray*)ud, g_strdup( path ) );
}

/// prefix 아래의 추적 중인 경로를 전부 대기 목록에 넣는다
static void watch_enqueue_tracked( mv_watcher* w, lss_cstr prefix, lss_i64 now_ms )
{
	GPtrArray*	paths = g_ptr_array_new_with_free_func( g_free );
	guint		i;

	log_state_foreach( w->repo, prefix, watch_collect, paths );
	for( i = 0; i < paths->len; i++ )
		watch_enqueue( w, g_ptr_array_index( paths, i ), now_ms );
	g_ptr_array_free( paths, TRUE );
}

/// ---- rename 짝짓기 ----

static void watch_ring_put( mv_watcher* w, lss_u32 cookie, lss_cstr from, lss_i64 now_ms )
{
	struct watch_move* m = &w->ring[ w->ring_next ];

	g_free( m->from );									/// 가장 오래된 칸을 덮어쓴다
	m->cookie = cookie;
	m->from = g_strdup( from );
	m->time = now_ms;
	w->ring_next = ( w->ring_next + 1 ) % WATCH_RING;
}

/// cookie 가 같은 FROM 경로를 꺼낸다(호출자가 g_free). 없거나 debounce 보다 오래됐으면 lss_null
static lss_str watch_ring_take( mv_watcher* w, lss_u32 cookie, lss_i64 now_ms )
{
	lss_u32 i;

	for( i = 0; i < WATCH_RING; i++ )
	{
		struct watch_move*	m = &w->ring[ i ];
		lss_str				from;

		if( lss_null == m->from || cookie != m->cookie )
			continue;
		from = m->from;
		m->from = lss_null;
		m->cookie = 0;
		if( now_ms - m->time > (lss_i64)repo_debounce_ms( w->repo ) )
		{
			g_free( from );								/// FROM 은 이미 삭제로 정리됐을 시간이다
			return lss_null;
		}
		return from;
	}
	return lss_null;
}

/// 파일 IN_MOVED_TO. 짝이 맞으면 바로 rename 스냅샷을 남기고, 아니면 TO 를 대기 목록에 넣는다
static void watch_on_moved_to( mv_watcher* w, lss_str to, lss_u32 cookie, lss_i64 now_ms )
{
	char		apath[ PATH_MAX ];
	char		hash[ MV_HASH_LEN + 1 ];
	struct stat	st;
	mv_snapshot	snap;
	lss_str		from = watch_ring_take( w, cookie, now_ms );
	lss_i32		seq;

	if( lss_null == from )
	{
		watch_enqueue( w, to, now_ms );
		return;
	}
	if( lss_null == log_state_hash( w->repo, from )
		|| -1 == repo_abs_path( w->repo, to, apath, sizeof apath )
		|| -1 == lstat( apath, &st ) || !S_ISREG( st.st_mode )
		|| (lss_u64)st.st_size > repo_max_file_bytes( w->repo )
		|| -1 == store_put( w->repo, apath, hash ) )
	{
		watch_enqueue( w, to, now_ms );					/// FROM 은 MOVED_FROM 때 이미 대기 목록에 있다
		g_free( from );
		return;
	}
	seq = log_append_snapshot( w->repo, MV_EV_RENAME, to, from, hash );
	if( -1 == seq )
	{
		watch_report( w, "이름 바뀐 파일을 기록하지 못했어요", to );
		watch_enqueue( w, to, now_ms );
		g_free( from );
		return;
	}
	g_hash_table_remove( w->pending, from );
	g_hash_table_remove( w->pending, to );

	memset( &snap, 0, sizeof snap );
	snap.seq = (lss_u32)seq;
	snap.time = (lss_i64)time( lss_null );
	snap.event = MV_EV_RENAME;
	snap.path = to;
	snap.old_path = from;
	snap.restore_from = 0;
	snprintf( snap.hash, sizeof snap.hash, "%s", hash );
	if( lss_null != w->cb.on_snapshot )
		w->cb.on_snapshot( &snap, w->cb.ud );
	g_free( from );
}

/// ---- 이벤트 분배 ----

/// 디렉토리 이벤트(IN_ISDIR)
static void watch_on_dir( mv_watcher* w, lss_u32 mask, lss_cstr rel, lss_i64 now_ms )
{
	if( 0 != ( mask & ( IN_CREATE | IN_MOVED_TO ) ) )
	{
		watch_add_tree( w, rel, lss_true, now_ms );		/// watch 전에 생긴 파일도 놓치지 않도록 안을 훑는다
		return;
	}
	if( 0 != ( mask & ( IN_DELETE | IN_MOVED_FROM ) ) )
	{
		if( 0 != ( mask & IN_MOVED_FROM ) )
			watch_drop_subtree( w, rel );				/// 옮겨 간 디렉토리의 wd 는 옛 경로를 가리키게 된다
		watch_enqueue_tracked( w, rel, now_ms );
	}
}

/// IN_Q_OVERFLOW: 이벤트를 잃었으니 watch 를 다시 걸고 전체를 한 번 훑는다
static void watch_on_overflow( mv_watcher* w, lss_i64 now_ms )
{
	/// 디버그 출력(G_MESSAGES_DEBUG=myvcs)에서만 보인다. 확인 스크립트가 넘침이 실제로 났는지 본다
	g_log( "myvcs", G_LOG_LEVEL_DEBUG, "watch: event queue overflow, rescanning" );
	g_hash_table_remove_all( w->pending );
	watch_add_tree( w, "", lss_false, now_ms );
	if( -1 == snapshot_rescan( w->repo, w->ig, lss_false, w->cb.on_snapshot, w->cb.ud ) )
		watch_report( w, "전체를 다시 확인하지 못했어요", "" );
}

static void watch_dispatch( mv_watcher* w, const struct inotify_event* ev, lss_i64 now_ms )
{
	char		rel[ PATH_MAX ];
	lss_cstr	dir;
	int			n;

	if( 0 != ( ev->mask & IN_Q_OVERFLOW ) )
	{
		watch_on_overflow( w, now_ms );
		return;
	}
	if( 0 != ( ev->mask & IN_IGNORED ) )
	{
		g_hash_table_remove( w->wds, GINT_TO_POINTER( ev->wd ) );
		return;
	}
	dir = g_hash_table_lookup( w->wds, GINT_TO_POINTER( ev->wd ) );
	if( lss_null == dir || 0 == ev->len )
		return;											/// IN_DELETE_SELF 는 부모의 IN_DELETE 가 처리한다

	n = '\0' == dir[ 0 ] ? snprintf( rel, sizeof rel, "%s", ev->name )
		: snprintf( rel, sizeof rel, "%s/%s", dir, ev->name );
	if( 0 > n || (size_t)n >= sizeof rel )
		return;
	if( lss_true == watch_ignored( w, rel ) )
		return;

	if( 0 != ( ev->mask & IN_ISDIR ) )
	{
		watch_on_dir( w, ev->mask, rel, now_ms );
		return;
	}
	if( 0 != ( ev->mask & IN_MOVED_FROM ) )
	{
		watch_ring_put( w, ev->cookie, rel, now_ms );
		watch_enqueue( w, rel, now_ms );				/// 짝이 안 오면 삭제로 정리된다
		return;
	}
	if( 0 != ( ev->mask & IN_MOVED_TO ) )
	{
		watch_on_moved_to( w, rel, ev->cookie, now_ms );
		return;
	}
	watch_enqueue( w, rel, now_ms );					/// CLOSE_WRITE, CREATE, DELETE, ATTRIB
}

/// ---- 공개 API ----

mv_watcher* watch_start( myvcs_repo* repo, const mv_callbacks* cb )
{
	mv_watcher*	w;
	lss_i32		saved;

	do
	{
		if( lss_null != repo )
			break;
		errno = EINVAL;
		return lss_null;
	} while( lss_false );

	w = calloc( 1, sizeof *w );
	if( lss_null == w )
		return lss_null;
	w->fd = -1;
	w->repo = repo;
	if( lss_null != cb )
		w->cb = *cb;
	w->wds = g_hash_table_new_full( g_direct_hash, g_direct_equal, lss_null, g_free );
	w->pending = g_hash_table_new_full( g_str_hash, g_str_equal, g_free, g_free );

	w->ig = ignore_new( repo_root( repo ) );
	if( lss_null == w->ig )
	{
		watch_stop( w );
		errno = ENOMEM;
		return lss_null;
	}
	w->fd = inotify_init1( IN_NONBLOCK | IN_CLOEXEC );
	if( -1 == w->fd )
	{
		saved = errno;
		watch_stop( w );
		errno = saved;
		return lss_null;
	}
	/// watch 를 먼저 건다: 스캔 중에 바뀐 파일도 이벤트로 잡힌다(중복은 해시 비교로 걸러진다)
	if( -1 == watch_add_tree( w, "", lss_false, mv_now_ms( ) )
		|| -1 == snapshot_rescan( repo, w->ig, lss_false, w->cb.on_snapshot, w->cb.ud ) )
	{
		saved = errno;
		watch_stop( w );
		errno = saved;
		return lss_null;
	}
	return w;
}

lss_i32 watch_fd( const mv_watcher* w )
{
	return lss_null == w ? -1 : w->fd;
}

lss_i32 watch_handle_events( mv_watcher* w, lss_i64 now_ms )
{
	char	buf[ PAGESIZE ] __attribute__(( aligned( __alignof__( struct inotify_event ) ) ));
	lss_i32	count = 0;

	do
	{
		if( lss_null != w && 0 <= w->fd )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	for( ;; )
	{
		ssize_t	len = read( w->fd, buf, sizeof buf );
		char*	ptr;

		if( -1 == len )
		{
			if( EINTR == errno )
				continue;
			if( EAGAIN == errno )
				break;									/// 큐를 다 비웠다
			return 0 == count ? -1 : count;
		}
		if( 0 == len )
			break;
		/// 가변 길이 이벤트 순회: sizeof( struct inotify_event ) + len
		for( ptr = buf; ptr < buf + len;
			ptr += sizeof( struct inotify_event ) + ( (struct inotify_event*)ptr )->len )
		{
			watch_dispatch( w, (const struct inotify_event*)ptr, now_ms );
			count++;
		}
	}
	return count;
}

lss_i32 watch_timeout_ms( const mv_watcher* w, lss_i64 now_ms )
{
	GHashTableIter	it;
	gpointer		key;
	gpointer		val;
	lss_i64			earliest = 0;
	lss_bool		any = lss_false;
	lss_i64			left;

	if( lss_null == w || 0 == g_hash_table_size( w->pending ) )
		return -1;
	g_hash_table_iter_init( &it, w->pending );
	while( g_hash_table_iter_next( &it, &key, &val ) )
	{
		lss_i64 d = *(const lss_i64*)val;

		if( lss_false == any || d < earliest )
			earliest = d;
		any = lss_true;
	}
	left = earliest - now_ms;
	if( 0 > left )
		return 0;
	if( (lss_i64)INT_MAX < left )
		return INT_MAX;
	return (lss_i32)left;
}

lss_i32 watch_flush( mv_watcher* w, lss_i64 now_ms )
{
	GPtrArray*		due;
	GHashTableIter	it;
	gpointer		key;
	gpointer		val;
	lss_i32			made = 0;
	guint			i;

	do
	{
		if( lss_null != w )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	if( 0 == g_hash_table_size( w->pending ) )
		return 0;
	due = g_ptr_array_new_with_free_func( g_free );
	g_hash_table_iter_init( &it, w->pending );
	while( g_hash_table_iter_next( &it, &key, &val ) )
	{
		if( *(const lss_i64*)val <= now_ms )
			g_ptr_array_add( due, g_strdup( (lss_cstr)key ) );
	}
	/// 순회가 끝난 뒤에 표에서 빼고 스냅샷을 만든다
	for( i = 0; i < due->len; i++ )
	{
		lss_cstr	rel = g_ptr_array_index( due, i );
		mv_snapshot	snap;
		lss_i32		ret;

		g_hash_table_remove( w->pending, rel );
		ret = snapshot_path( w->repo, w->ig, rel, lss_false, &snap );
		if( 1 == ret )
		{
			made++;
			if( lss_null != w->cb.on_snapshot )
				w->cb.on_snapshot( &snap, w->cb.ud );
		}
		else if( -1 == ret )
			watch_report( w, "스냅샷을 만들지 못했어요", rel );
	}
	g_ptr_array_free( due, TRUE );
	return made;
}

lss_u32 watch_dir_count( const mv_watcher* w )
{
	return lss_null == w ? 0 : (lss_u32)g_hash_table_size( w->wds );
}

void watch_stop( mv_watcher* w )
{
	lss_u32 i;

	if( lss_null == w )
		return;
	if( 0 <= w->fd )
		close( w->fd );									/// fd 를 닫으면 커널이 watch 를 모두 뗀다
	if( lss_null != w->wds )
		g_hash_table_destroy( w->wds );
	if( lss_null != w->pending )
		g_hash_table_destroy( w->pending );
	for( i = 0; i < WATCH_RING; i++ )
		g_free( w->ring[ i ].from );
	ignore_free( w->ig );
	free( w );
}
