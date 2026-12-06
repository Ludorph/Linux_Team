/// GTK 를 쓰지 않는 모델 계층: log 를 읽어 타임라인 행·요약·diff 를 만들고, 커밋·복원을 감싼다
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <glib.h>

#include "model.h"

struct gv_model
{
	myvcs_repo*		repo;
	mv_ignore*		ig;
	mv_log			log;
	GArray*			rows;			/// gv_row
	gv_summary		sum;
	GHashTable*		offline;		/// 시작 스캔으로 생긴 seq 집합 (GUINT_TO_POINTER)
};

/// ---- 열기, 닫기 ----

gv_model* gv_model_open( lss_cstr root, lss_bool writable )
{
	gv_model*	m;
	lss_i32		saved;

	do
	{
		if( lss_null != root && '\0' != root[ 0 ] )
			break;
		errno = EINVAL;
		return lss_null;
	} while( lss_false );

	m = g_new0( gv_model, 1 );
	m->rows = g_array_new( FALSE, TRUE, sizeof( gv_row ) );
	m->offline = g_hash_table_new( g_direct_hash, g_direct_equal );
	m->repo = repo_open( root, writable );
	if( lss_null == m->repo )
		goto fail;
	m->ig = ignore_new( repo_root( m->repo ) );
	if( lss_null == m->ig )
	{
		errno = ENOMEM;
		goto fail;
	}
	if( -1 == gv_model_reload( m ) )
		goto fail;
	return m;

fail:
	saved = errno;
	gv_model_close( m );
	errno = saved;
	return lss_null;
}

void gv_model_close( gv_model* m )
{
	if( lss_null == m )
		return;
	log_free( &m->log );
	g_array_free( m->rows, TRUE );
	g_hash_table_destroy( m->offline );
	ignore_free( m->ig );
	repo_close( m->repo );
	g_free( m );
}

myvcs_repo* gv_model_repo( gv_model* m )
{
	return lss_null == m ? lss_null : m->repo;
}

lss_cstr gv_model_root( const gv_model* m )
{
	return lss_null == m ? lss_null : repo_root( m->repo );
}

void gv_model_mark_offline( gv_model* m, lss_u32 seq )
{
	if( lss_null != m )
		g_hash_table_add( m->offline, GUINT_TO_POINTER( seq ) );
}

/// ---- 행과 요약 ----

static void gv_count_tracked( lss_cstr path, lss_cstr hash, lss_ptr ud )
{
	( void )path;
	( void )hash;
	( *(lss_u32*)ud )++;
}

static lss_u32 gv_commit_file_count( const mv_log* log, lss_u32 commit_id )
{
	mv_change*	ch = lss_null;
	lss_u32		n = 0;

	if( -1 == log_commit_changes( log, commit_id, &ch, &n ) )
		return 0;
	log_changes_free( ch, n );
	return n;
}

static lss_i32 gv_push_row( gv_model* m, gv_row_kind kind, const mv_entry* e, lss_i32 parent )
{
	gv_row row;

	memset( &row, 0, sizeof row );
	row.kind = kind;
	row.parent = parent;
	if( MV_ENTRY_COMMIT == e->kind )
	{
		row.commit = &e->commit;
		row.time = e->commit.time;
		row.count = gv_commit_file_count( &m->log, e->commit.id );
	}
	else
	{
		row.snap = &e->snap;
		row.time = e->snap.time;
	}
	g_array_append_val( m->rows, row );
	return (lss_i32)m->rows->len - 1;
}

/// 최신순으로 훑으며 행을 만든다.
/// 마지막 커밋 뒤의 스냅샷은 맨 위(parent -1). 커밋 뒤에는 그 커밋 범위의 스냅샷이 parent = 커밋 행으로 온다.
/// baseline 은 행을 만들지 않는다. 미커밋 스냅샷 중 시작 스캔 것(offline)이 2개 이상이면 OFFLINE 행 아래로 묶는다
static void gv_build_rows( gv_model* m )
{
	lss_i32	parent = -1;		/// 지금 훑는 스냅샷이 속한 커밋 행, 미커밋이면 -1
	lss_i32	offline_row = -1;
	lss_u32	offline_total = 0;
	lss_u32	i;

	g_array_set_size( m->rows, 0 );

	/// 미커밋 offline 스냅샷 수를 먼저 센다 (1개뿐이면 묶지 않는다)
	for( i = m->log.count; 0 < i; i-- )
	{
		const mv_entry* e = &m->log.entries[ i - 1 ];

		if( MV_ENTRY_COMMIT == e->kind )
			break;
		if( MV_EV_BASELINE != e->snap.event
			&& g_hash_table_contains( m->offline, GUINT_TO_POINTER( e->snap.seq ) ) )
			offline_total++;
	}

	for( i = m->log.count; 0 < i; i-- )
	{
		const mv_entry* e = &m->log.entries[ i - 1 ];

		if( MV_ENTRY_COMMIT == e->kind )
		{
			parent = gv_push_row( m, GV_ROW_COMMIT, e, -1 );
			continue;
		}
		if( MV_EV_BASELINE == e->snap.event )
			continue;
		if( -1 == parent && 2 <= offline_total
			&& g_hash_table_contains( m->offline, GUINT_TO_POINTER( e->snap.seq ) ) )
		{
			if( -1 == offline_row )
			{
				offline_row = gv_push_row( m, GV_ROW_OFFLINE, e, -1 );
				g_array_index( m->rows, gv_row, offline_row ).count = offline_total;
			}
			gv_push_row( m, GV_ROW_SNAPSHOT, e, offline_row );
			continue;
		}
		gv_push_row( m, GV_ROW_SNAPSHOT, e, parent );
	}
}

/// 마지막 커밋 이후 실제로 바뀐 파일 수 (변경사항 탭과 같은 기준)
static lss_u32 gv_changed_files( const mv_log* log )
{
	mv_change*	ch = lss_null;
	lss_u32		n = 0;

	if( -1 == log_pending( log, &ch, &n ) )
		return 0;
	log_changes_free( ch, n );
	return n;
}

static void gv_build_summary( gv_model* m )
{
	lss_bool	after_commit = lss_true;	/// 뒤에서부터 훑어 첫 커밋을 만나기 전까지가 미커밋
	lss_u32		i;

	memset( &m->sum, 0, sizeof m->sum );
	for( i = m->log.count; 0 < i; i-- )
	{
		const mv_entry* e = &m->log.entries[ i - 1 ];

		if( MV_ENTRY_COMMIT == e->kind )
		{
			m->sum.commits++;
			after_commit = lss_false;
			continue;
		}
		if( lss_true == after_commit )
			m->sum.pending++;
		if( 0 == m->sum.last_change )
			m->sum.last_change = e->snap.time;
	}
	m->sum.changed = gv_changed_files( &m->log );
	log_state_foreach( m->repo, "", gv_count_tracked, &m->sum.tracked );
}

lss_i32 gv_model_reload( gv_model* m )
{
	mv_log fresh;

	do
	{
		if( lss_null != m )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	if( -1 == log_load( m->repo, &fresh ) )
		return -1;
	g_array_set_size( m->rows, 0 );					/// 옛 log 를 가리키는 행을 먼저 비운다
	log_free( &m->log );
	m->log = fresh;
	gv_build_rows( m );
	gv_build_summary( m );
	return 0;
}

const mv_snapshot* gv_model_snapshot( const gv_model* m, lss_u32 seq )
{
	if( lss_null == m )
		return lss_null;
	return log_find_snapshot( &m->log, seq );
}

lss_u32 gv_model_base_seq( const gv_model* m, lss_cstr path )
{
	lss_i64 i;
	lss_i64 last_commit = -1;

	if( lss_null == m || lss_null == path )
		return 0;
	for( i = (lss_i64)m->log.count - 1; 0 <= i; i-- )
		if( MV_ENTRY_COMMIT == m->log.entries[ i ].kind )
		{
			last_commit = i;
			break;
		}
	/// 마지막 커밋 레코드보다 앞에서 path 를 가장 늦게 기록한 스냅샷
	for( i = last_commit - 1; 0 <= i; i-- )
	{
		const mv_entry* e = &m->log.entries[ i ];

		if( MV_ENTRY_SNAPSHOT != e->kind || 0 != strcmp( e->snap.path, path ) )
			continue;
		return 0 == strcmp( e->snap.hash, "-" ) ? 0 : e->snap.seq;	/// 그때 이미 삭제였으면 되돌릴 내용이 없다
	}
	return 0;
}

const gv_row* gv_model_rows( const gv_model* m, lss_u32* count )
{
	if( lss_null != count )
		*count = lss_null == m ? 0 : m->rows->len;
	if( lss_null == m || 0 == m->rows->len )
		return lss_null;
	return (const gv_row*)m->rows->data;
}

gv_summary gv_model_summary( const gv_model* m )
{
	gv_summary empty;

	if( lss_null != m )
		return m->sum;
	memset( &empty, 0, sizeof empty );
	return empty;
}

lss_i32 gv_model_pending( gv_model* m, mv_change** out, lss_u32* count )
{
	if( lss_null == m )
	{
		errno = EINVAL;
		return -1;
	}
	return log_pending( &m->log, out, count );
}

lss_i32 gv_model_commit_files( gv_model* m, lss_u32 commit_id, mv_change** out, lss_u32* count )
{
	if( lss_null == m )
	{
		errno = EINVAL;
		return -1;
	}
	return log_commit_changes( &m->log, commit_id, out, count );
}

/// ---- diff ----

static lss_bool gv_hash_absent( lss_cstr h )
{
	return lss_null == h || '\0' == h[ 0 ] || 0 == strcmp( h, "-" );
}

/// 해시의 내용을 읽는다. 없음이면 길이 0 과 missing = lss_true
static lss_i32 gv_load_hash( gv_model* m, lss_cstr hash, lss_str* buf, lss_u64* len, lss_bool* missing )
{
	*buf = lss_null;
	*len = 0;
	*missing = gv_hash_absent( hash );
	if( lss_true == *missing )
		return 0;
	return store_read( m->repo, hash, buf, len );
}

/// 디스크의 파일을 읽는다. 없거나 일반 파일이 아니면 missing = lss_true
static lss_i32 gv_load_disk( gv_model* m, lss_cstr path, lss_str* buf, lss_u64* len, lss_bool* missing )
{
	char		apath[ PATH_MAX ];
	struct stat	st;
	lss_i32		fd;
	lss_str		data;
	lss_u64		off = 0;

	*buf = lss_null;
	*len = 0;
	*missing = lss_false;
	if( -1 == repo_abs_path( m->repo, path, apath, sizeof apath ) )
		return -1;
	if( -1 == lstat( apath, &st ) )
	{
		if( ENOENT != errno && ENOTDIR != errno )
			return -1;
		*missing = lss_true;
		return 0;
	}
	if( !S_ISREG( st.st_mode ) )
	{
		*missing = lss_true;
		return 0;
	}

	fd = open( apath, O_RDONLY | O_CLOEXEC );
	if( -1 == fd )
		return -1;
	data = malloc( (size_t)st.st_size + 1 );
	if( lss_null == data )
	{
		close( fd );
		errno = ENOMEM;
		return -1;
	}
	while( off < (lss_u64)st.st_size )
	{
		ssize_t n = read( fd, data + off, (size_t)( (lss_u64)st.st_size - off ) );

		if( -1 == n && EINTR == errno )
			continue;
		if( -1 == n )
		{
			lss_i32 saved = errno;

			free( data );
			close( fd );
			errno = saved;
			return -1;
		}
		if( 0 == n )
			break;									/// 읽는 사이 파일이 줄었다
		off += (lss_u64)n;
	}
	close( fd );
	data[ off ] = '\0';
	*buf = data;
	*len = off;
	return 0;
}

static void gv_diff_doc_init( gv_diff_doc* d )
{
	memset( d, 0, sizeof *d );
}

static lss_i32 gv_diff_finish( gv_diff_doc* d )
{
	if( 0 == diff_buffers( d->a, d->alen, d->b, d->blen, &d->diff ) )
		return 0;
	{
		lss_i32 saved = errno;

		gv_diff_doc_free( d );
		errno = saved;
	}
	return -1;
}

lss_i32 gv_diff_hashes( gv_model* m, lss_cstr a_hash, lss_cstr b_hash, gv_diff_doc* out )
{
	do
	{
		if( lss_null != m && lss_null != out )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	gv_diff_doc_init( out );
	if( -1 == gv_load_hash( m, a_hash, &out->a, &out->alen, &out->a_missing )
		|| -1 == gv_load_hash( m, b_hash, &out->b, &out->blen, &out->b_missing ) )
	{
		lss_i32 saved = errno;

		gv_diff_doc_free( out );
		errno = saved;
		return -1;
	}
	return gv_diff_finish( out );
}

lss_i32 gv_diff_to_disk( gv_model* m, lss_cstr a_hash, lss_cstr path, gv_diff_doc* out )
{
	do
	{
		if( lss_null != m && lss_null != out && lss_null != path && '\0' != path[ 0 ] )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	gv_diff_doc_init( out );
	if( -1 == gv_load_hash( m, a_hash, &out->a, &out->alen, &out->a_missing )
		|| -1 == gv_load_disk( m, path, &out->b, &out->blen, &out->b_missing ) )
	{
		lss_i32 saved = errno;

		gv_diff_doc_free( out );
		errno = saved;
		return -1;
	}
	return gv_diff_finish( out );
}

lss_i32 gv_diff_snapshot( gv_model* m, lss_u32 seq, gv_diff_doc* out )
{
	const mv_snapshot*	s;
	lss_i8				prev[ MV_HASH_LEN + 1 ];
	lss_cstr			before_path;

	do
	{
		if( lss_null != m && lss_null != out )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	s = log_find_snapshot( &m->log, seq );
	if( lss_null == s )
	{
		errno = EINVAL;									/// 없는 seq 이거나 커밋 레코드
		return -1;
	}
	/// 이름 변경은 새 경로가 아니라 옛 경로의 직전 버전과 비교한다
	before_path = ( MV_EV_RENAME == s->event && lss_null != s->old_path ) ? s->old_path : s->path;
	if( -1 == log_prev_hash( &m->log, before_path, seq, prev ) )
		return -1;
	return gv_diff_hashes( m, prev, s->hash, out );
}

void gv_diff_doc_free( gv_diff_doc* d )
{
	if( lss_null == d )
		return;
	diff_free( &d->diff );
	free( d->a );										/// store_read 와 gv_load_disk 모두 malloc
	free( d->b );
	memset( d, 0, sizeof *d );
}

/// ---- 커밋, 복원 ----

lss_i32 gv_commit( gv_model* m, mv_watcher* w, lss_cstr message )
{
	lss_str	msg;
	lss_i32	id;
	lss_i32	saved;

	do
	{
		if( lss_null != m && lss_null != message )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	msg = g_strstrip( g_strdup( message ) );
	if( '\0' == msg[ 0 ] )
	{
		g_free( msg );
		errno = EINVAL;
		return -1;
	}
	/// 저장 직후(아직 읽지 않은 이벤트, 디바운스 대기 중)에 커밋해도 그 변경이 빠지지 않게 먼저 기록한다
	if( lss_null != w )
		watch_handle_events( w, mv_now_ms( ) );
	if( lss_null != w && -1 == watch_flush( w, INT64_MAX ) )
	{
		saved = errno;
		g_free( msg );
		errno = saved;
		return -1;
	}
	/// 스냅샷이 있어도 고쳤다가 되돌려서 바뀐 파일이 없으면 커밋하지 않는다 (변경사항 탭과 같은 기준).
	/// 방금 기록한 것까지 보려고 log 를 새로 읽는다. m->log 는 화면 행이 가리키므로 건드리지 않는다
	{
		mv_log fresh;

		if( -1 == log_load( m->repo, &fresh ) )
		{
			saved = errno;
			g_free( msg );
			errno = saved;
			return -1;
		}
		if( 0 == gv_changed_files( &fresh ) )
		{
			log_free( &fresh );
			g_free( msg );
			errno = ENOENT;
			return -1;
		}
		log_free( &fresh );
	}
	id = log_append_commit( m->repo, msg, lss_false );
	saved = errno;
	g_free( msg );
	errno = saved;
	return id;
}

lss_i32 gv_restore( gv_model* m, lss_cstr path, lss_u32 seq, lss_u32* out_backup )
{
	if( lss_null == m )
	{
		errno = EINVAL;
		return -1;
	}
	return restore_file( m->repo, m->ig, path, seq, out_backup );
}

/// ---- 화면 문구 ----

static GDateTime* gv_local( lss_i64 t )
{
	return g_date_time_new_from_unix_local( t );
}

/// 같은 날이면 0, 하루 전이면 1, ... (로컬 달력 기준)
static lss_i32 gv_days_between( GDateTime* a, GDateTime* b )
{
	GDate da;
	GDate db;

	g_date_clear( &da, 1 );
	g_date_clear( &db, 1 );
	g_date_set_dmy( &da, (GDateDay)g_date_time_get_day_of_month( a ),
		(GDateMonth)g_date_time_get_month( a ), (GDateYear)g_date_time_get_year( a ) );
	g_date_set_dmy( &db, (GDateDay)g_date_time_get_day_of_month( b ),
		(GDateMonth)g_date_time_get_month( b ), (GDateYear)g_date_time_get_year( b ) );
	return g_date_days_between( &da, &db );
}

static lss_str gv_month_day( GDateTime* dt, GDateTime* now )
{
	if( g_date_time_get_year( dt ) != g_date_time_get_year( now ) )
		return g_strdup_printf( "%d년 %d월 %d일", g_date_time_get_year( dt ),
			g_date_time_get_month( dt ), g_date_time_get_day_of_month( dt ) );
	return g_strdup_printf( "%d월 %d일", g_date_time_get_month( dt ), g_date_time_get_day_of_month( dt ) );
}

lss_str gv_format_relative( lss_i64 t, lss_i64 now )
{
	GDateTime*	dt;
	GDateTime*	nw;
	lss_i64		diff = now - t;
	lss_i32		days;
	lss_str		out;

	if( 60 > diff )
		return g_strdup( "방금" );						/// 시계가 조금 어긋나 미래 시각이어도 "방금"
	if( 3600 > diff )
		return g_strdup_printf( "%d분 전", (lss_i32)( diff / 60 ) );

	dt = gv_local( t );
	nw = gv_local( now );
	days = gv_days_between( dt, nw );
	if( 0 == days )
		out = g_strdup_printf( "%d시간 전", (lss_i32)( diff / 3600 ) );
	else if( 1 == days )
		out = g_strdup_printf( "어제 %02d:%02d", g_date_time_get_hour( dt ), g_date_time_get_minute( dt ) );
	else
		out = gv_month_day( dt, nw );
	g_date_time_unref( dt );
	g_date_time_unref( nw );
	return out;
}

lss_str gv_format_day( lss_i64 t, lss_i64 now )
{
	static const lss_cstr weekdays[] = { "", "월", "화", "수", "목", "금", "토", "일" };	/// GDateTime: 1 = 월요일
	GDateTime*	dt = gv_local( t );
	GDateTime*	nw = gv_local( now );
	lss_i32		days = gv_days_between( dt, nw );
	lss_str		md;
	lss_str		out;

	if( 0 == days )
		out = g_strdup( "오늘" );
	else if( 1 == days )
		out = g_strdup( "어제" );
	else
	{
		md = gv_month_day( dt, nw );
		out = g_strdup_printf( "%s (%s)", md, weekdays[ g_date_time_get_day_of_week( dt ) ] );
		g_free( md );
	}
	g_date_time_unref( dt );
	g_date_time_unref( nw );
	return out;
}

lss_str gv_format_moment( lss_i64 t, lss_i64 now )
{
	GDateTime*	dt = gv_local( t );
	GDateTime*	nw = gv_local( now );
	lss_i32		days = gv_days_between( dt, nw );
	lss_str		hm = g_date_time_format( dt, "%H:%M" );
	lss_str		md;
	lss_str		out;

	if( 0 == days )
		out = g_strdup_printf( "오늘 %s", hm );
	else if( 1 == days )
		out = g_strdup_printf( "어제 %s", hm );
	else
	{
		md = gv_month_day( dt, nw );
		out = g_strdup_printf( "%s %s", md, hm );
		g_free( md );
	}
	g_free( hm );
	g_date_time_unref( dt );
	g_date_time_unref( nw );
	return out;
}

lss_cstr gv_status_label( mv_change_status st )
{
	switch( st )
	{
	case MV_CH_ADDED:		return "추가";
	case MV_CH_DELETED:		return "삭제";
	case MV_CH_RENAMED:		return "이름 변경";
	case MV_CH_MODIFIED:
	default:				return "수정";
	}
}

lss_cstr gv_event_label( mv_event ev )
{
	switch( ev )
	{
	case MV_EV_BASELINE:	return "기준 상태";
	case MV_EV_CREATE:		return "새 파일";
	case MV_EV_MODIFY:		return "자동 저장";
	case MV_EV_DELETE:		return "삭제";
	case MV_EV_RENAME:		return "이름 변경";
	case MV_EV_RESTORE:		return "복원";
	}
	return "변경";
}

lss_str gv_errno_message( lss_i32 err )
{
	switch( err )
	{
	case EWOULDBLOCK:	return g_strdup( "다른 myvcs가 이 저장소를 쓰고 있어요" );
	case ENOENT:		return g_strdup( "저장소를 찾지 못했어요" );
	case EROFS:			return g_strdup( "읽기 전용으로 열려 있어서 바꿀 수 없어요" );
	case EPERM:			return g_strdup( "기록하지 않는 파일이라 복원할 수 없어요" );
	case EISDIR:		return g_strdup( "같은 이름의 폴더가 있어서 복원할 수 없어요" );
	case EFBIG:			return g_strdup( "파일이 너무 커서 복원할 수 없어요" );
	case ENOSPC:		return g_strdup( "디스크 공간이 부족해요" );
	case EACCES:		return g_strdup( "권한이 없어서 할 수 없어요" );
	}
	return g_strdup_printf( "문제가 생겼어요: %s", g_strerror( err ) );
}
