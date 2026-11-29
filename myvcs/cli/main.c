#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../core/myvcs.h"

#define MSG_NO_REPO		"저장소를 찾을 수 없어요. 먼저 myvcs init 을 실행하세요"
#define MSG_LOCKED		"다른 myvcs가 이 저장소를 쓰고 있어요"
#define WATCH_POLL_CAP	1000		/// 시그널 경합 대비: poll 이 이 시간(ms) 이상 잠들지 않게 한다

/// 열린 저장소와 현재 위치
typedef struct cli_ctx
{
	char		root[ PATH_MAX ];
	char		cwd[ PATH_MAX ];
	myvcs_repo*	repo;
} cli_ctx;

static volatile sig_atomic_t g_stop = 0;

static void cli_usage( void )
{
	fputs(
		"사용법: myvcs <명령> [인자]\n"
		"  init [dir]               저장소를 만들어요\n"
		"  watch                    변경을 감시해요 (Ctrl+C 로 종료)\n"
		"  status                   커밋되지 않은 변경사항을 보여줘요\n"
		"  log                      기록을 최신순으로 보여줘요\n"
		"  commit -m <메시지>       변경사항을 커밋해요\n"
		"  show c<id>               커밋의 변경사항을 보여줘요\n"
		"  diff <seq|경로>          변경 내용을 보여줘요\n"
		"  restore <경로> <seq>     파일을 그 시점으로 복원해요\n",
		stderr );
}

/// 저장소를 찾아 연다. 실패하면 메시지를 출력하고 -1
static lss_i32 cli_open( cli_ctx* ctx, lss_bool writable )
{
	ctx->repo = lss_null;
	if( lss_null == getcwd( ctx->cwd, sizeof ctx->cwd ) )
	{
		fprintf( stderr, "현재 폴더를 알 수 없어요: %s\n", strerror( errno ) );
		return -1;
	}
	if( -1 == repo_find_root( ctx->cwd, ctx->root, sizeof ctx->root ) )
	{
		fprintf( stderr, "%s\n", MSG_NO_REPO );
		return -1;
	}
	ctx->repo = repo_open( ctx->root, writable );
	if( lss_null == ctx->repo )
	{
		if( lss_true == writable && ( EWOULDBLOCK == errno || EAGAIN == errno ) )
			fprintf( stderr, "%s\n", MSG_LOCKED );
		else
			fprintf( stderr, "저장소를 열지 못했어요: %s\n", strerror( errno ) );
		return -1;
	}
	return 0;
}

/// 명령행 경로(cwd 기준 또는 절대)를 저장소 상대 경로로 바꾼다. 저장소 밖이면 -1
static lss_i32 cli_rel_path( const cli_ctx* ctx, lss_cstr arg, lss_str out, size_t size )
{
	char		full[ PATH_MAX * 2 + 2 ];
	char		norm[ PATH_MAX ];
	lss_str		save = lss_null;
	lss_str		tok;
	size_t		len = 0;
	size_t		rlen = strlen( ctx->root );
	int			n;

	if( '\0' == arg[ 0 ] )
		return -1;
	if( '/' == arg[ 0 ] )
		n = snprintf( full, sizeof full, "%s", arg );
	else
		n = snprintf( full, sizeof full, "%s/%s", ctx->cwd, arg );
	if( 0 > n || (size_t)n >= sizeof full )
		return -1;

	norm[ 0 ] = '\0';
	for( tok = strtok_r( full, "/", &save ); lss_null != tok; tok = strtok_r( lss_null, "/", &save ) )
	{
		size_t tl;

		if( 0 == strcmp( tok, "." ) )
			continue;
		if( 0 == strcmp( tok, ".." ) )
		{
			while( 0 < len && '/' != norm[ len - 1 ] )
				len--;
			if( 0 < len )
				len--;						/// 앞의 '/' 도 지운다
			norm[ len ] = '\0';
			continue;
		}
		tl = strlen( tok );
		if( len + 1 + tl >= sizeof norm )
			return -1;
		norm[ len++ ] = '/';
		memcpy( norm + len, tok, tl );
		len += tl;
		norm[ len ] = '\0';
	}

	if( 1 == rlen && '/' == ctx->root[ 0 ] )
		rlen = 0;
	if( 0 != strncmp( norm, ctx->root, rlen ) || '/' != norm[ rlen ] || '\0' == norm[ rlen + 1 ] )
		return -1;
	if( strlen( norm + rlen + 1 ) >= size )
		return -1;
	memcpy( out, norm + rlen + 1, strlen( norm + rlen + 1 ) + 1 );
	return 0;
}

/// 변경 목록을 status 형식으로 출력한다
static void cli_print_changes( const mv_change* ch, lss_u32 count )
{
	lss_u32 i;

	for( i = 0; i < count; i++ )
	{
		if( MV_CH_RENAMED == ch[ i ].status )
			printf( "R %s -> %s (%u)\n", ch[ i ].old_path, ch[ i ].path, (unsigned)ch[ i ].snapshot_count );
		else
			printf( "%c %s (%u)\n", (char)ch[ i ].status, ch[ i ].path, (unsigned)ch[ i ].snapshot_count );
	}
}

static lss_cstr cli_event_name( mv_event ev )
{
	switch( ev )
	{
	case MV_EV_BASELINE:	return "baseline";
	case MV_EV_CREATE:		return "create";
	case MV_EV_MODIFY:		return "modify";
	case MV_EV_DELETE:		return "delete";
	case MV_EV_RENAME:		return "rename";
	case MV_EV_RESTORE:		return "restore";
	}
	return "?";
}

/// 파일 전체를 읽는다. 없으면 빈 버퍼(성공). 그 밖의 실패는 -1. buf 는 free 로 해제
static lss_i32 cli_read_file( lss_cstr abs_path, lss_str* buf, lss_u64* len )
{
	FILE*	fp = fopen( abs_path, "rb" );
	lss_str	data = lss_null;
	size_t	used = 0;
	size_t	cap = 0;

	*buf = lss_null;
	*len = 0;
	if( lss_null == fp )
		return ENOENT == errno ? 0 : -1;
	for( ;; )
	{
		size_t got;

		if( used + 4096 + 1 > cap )
		{
			lss_str grown;

			cap = 0 == cap ? 8192 : cap * 2;
			grown = realloc( data, cap );
			if( lss_null == grown )
			{
				free( data );
				fclose( fp );
				errno = ENOMEM;
				return -1;
			}
			data = grown;
		}
		got = fread( data + used, 1, 4096, fp );
		used += got;
		if( 4096 > got )
			break;
	}
	if( 0 != ferror( fp ) )
	{
		int saved = errno;

		free( data );
		fclose( fp );
		errno = saved;
		return -1;
	}
	fclose( fp );
	*buf = data;
	*len = used;
	return 0;
}

/// 저장소 객체를 읽는다. "" 이나 "-" 는 빈 버퍼
static lss_i32 cli_load_hash( const cli_ctx* ctx, lss_cstr hash, lss_str* buf, lss_u64* len )
{
	*buf = lss_null;
	*len = 0;
	if( '\0' == hash[ 0 ] || 0 == strcmp( hash, "-" ) )
		return 0;
	return store_read( ctx->repo, hash, buf, len );
}

/// a 와 b 를 비교해 출력한다. 성공 0, 실패 -1 (메시지 출력)
static lss_i32 cli_print_diff( lss_cstr a, lss_u64 alen, lss_cstr b, lss_u64 blen )
{
	mv_diff	d;
	lss_u32	i;

	if( -1 == diff_buffers( a, alen, b, blen, &d ) )
	{
		fprintf( stderr, "비교하지 못했어요: %s\n", strerror( errno ) );
		return -1;
	}
	if( lss_true == d.binary )
	{
		puts( "바이너리 파일이라 미리볼 수 없어요" );
		diff_free( &d );
		return 0;
	}
	for( i = 0; i < d.count; i++ )
	{
		putchar( d.lines[ i ].op );
		if( 0 < d.lines[ i ].len )
			fwrite( d.lines[ i ].text, 1, d.lines[ i ].len, stdout );
		putchar( '\n' );
	}
	diff_free( &d );
	return 0;
}

/// ---------------------------------------------------------------- init

static lss_i32 cmd_init( lss_i32 argc, lss_str* argv )
{
	char		abs_dir[ PATH_MAX ];
	lss_cstr	dir = 2 < argc ? argv[ 2 ] : ".";
	myvcs_repo*	repo;
	mv_log		log;
	lss_u32		files = 0;
	lss_u32		i;

	if( lss_null == realpath( dir, abs_dir ) )
	{
		fprintf( stderr, "폴더를 찾을 수 없어요: %s\n", strerror( errno ) );
		return 1;
	}
	if( -1 == myvcs_init( abs_dir ) )
	{
		if( EEXIST == errno )
			fprintf( stderr, "이미 저장소가 있어요\n" );
		else
			fprintf( stderr, "저장소를 만들지 못했어요: %s\n", strerror( errno ) );
		return 1;
	}
	repo = repo_open( abs_dir, lss_false );
	if( lss_null != repo )
	{
		if( 0 == log_load( repo, &log ) )
		{
			for( i = 0; i < log.count; i++ )
				if( MV_ENTRY_SNAPSHOT == log.entries[ i ].kind )
					files++;
			log_free( &log );
		}
		repo_close( repo );
	}
	printf( "저장소를 만들었어요: %s (파일 %u개, c0)\n", abs_dir, (unsigned)files );
	return 0;
}

/// ---------------------------------------------------------------- watch

static void cli_on_signal( int signo )
{
	(void)signo;
	g_stop = 1;
}

static void cli_on_snapshot( const mv_snapshot* snap, lss_ptr ud )
{
	(void)ud;
	if( MV_EV_RENAME == snap->event && lss_null != snap->old_path )
		printf( "#%u rename %s -> %s\n", (unsigned)snap->seq, snap->old_path, snap->path );
	else
		printf( "#%u %s %s\n", (unsigned)snap->seq, cli_event_name( snap->event ), snap->path );
	fflush( stdout );
}

static void cli_on_error( lss_cstr message, lss_ptr ud )
{
	(void)ud;
	fprintf( stderr, "오류: %s\n", message );
}

static lss_i32 cmd_watch( void )
{
	cli_ctx			ctx;
	mv_callbacks	cb;
	mv_watcher*		w;
	struct sigaction sa;
	struct pollfd	pfd;
	lss_i32			rc = 0;

	if( -1 == cli_open( &ctx, lss_true ) )
		return 1;
	if( lss_true == repo_on_remote_fs( ctx.root ) )
		puts( "경고: 이 폴더는 Windows 드라이브 또는 VirtualBox 공유 폴더라 변경을 감지하지 못할 수 있어요" );

	memset( &sa, 0, sizeof sa );
	sa.sa_handler = cli_on_signal;
	sigemptyset( &sa.sa_mask );
	sa.sa_flags = 0;								/// SA_RESTART 없음: poll 이 EINTR 로 돌아온다
	sigaction( SIGINT, &sa, lss_null );
	sigaction( SIGTERM, &sa, lss_null );

	memset( &cb, 0, sizeof cb );
	cb.on_snapshot = cli_on_snapshot;
	cb.on_error = cli_on_error;
	cb.ud = lss_null;
	w = watch_start( ctx.repo, &cb );
	if( lss_null == w )
	{
		fprintf( stderr, "감시를 시작하지 못했어요: %s\n", strerror( errno ) );
		repo_close( ctx.repo );
		return 1;
	}
	printf( "감시를 시작했어요: %s\n", ctx.root );
	fflush( stdout );

	pfd.fd = watch_fd( w );
	pfd.events = POLLIN;
	pfd.revents = 0;
	while( 0 == g_stop )
	{
		lss_i32 timeout = watch_timeout_ms( w, mv_now_ms() );
		lss_i32 ret;

		if( 0 > timeout || WATCH_POLL_CAP < timeout )
			timeout = WATCH_POLL_CAP;
		ret = poll( &pfd, 1, timeout );
		if( -1 == ret )
		{
			if( EINTR == errno )
			{
				if( 0 != g_stop )
					break;
				continue;
			}
			fprintf( stderr, "poll 실패: %s\n", strerror( errno ) );
			rc = 1;
			break;
		}
		if( -1 == watch_handle_events( w, mv_now_ms() ) || -1 == watch_flush( w, mv_now_ms() ) )
		{
			fprintf( stderr, "감시 중 오류: %s\n", strerror( errno ) );
			rc = 1;
			break;
		}
	}

	/// 디바운스 대기 중인 변경도 버리지 않고 기록한다
	if( -1 == watch_flush( w, INT64_MAX ) )
	{
		fprintf( stderr, "남은 변경을 기록하지 못했어요: %s\n", strerror( errno ) );
		rc = 1;
	}
	puts( "감시를 멈췄어요" );
	fflush( stdout );
	watch_stop( w );
	repo_close( ctx.repo );
	return rc;
}

/// ---------------------------------------------------------------- status / show / log

static lss_i32 cmd_status( void )
{
	cli_ctx		ctx;
	mv_log		log;
	mv_change*	ch = lss_null;
	lss_u32		count = 0;

	if( -1 == cli_open( &ctx, lss_false ) )
		return 1;
	if( -1 == log_load( ctx.repo, &log ) )
	{
		fprintf( stderr, "기록을 읽지 못했어요: %s\n", strerror( errno ) );
		repo_close( ctx.repo );
		return 1;
	}
	if( -1 == log_pending( &log, &ch, &count ) )
	{
		fprintf( stderr, "변경사항을 계산하지 못했어요: %s\n", strerror( errno ) );
		log_free( &log );
		repo_close( ctx.repo );
		return 1;
	}
	if( 0 == count )
		puts( "변경사항이 모두 커밋됐어요" );
	else
		cli_print_changes( ch, count );
	log_changes_free( ch, count );
	log_free( &log );
	repo_close( ctx.repo );
	return 0;
}

static lss_i32 cmd_show( lss_i32 argc, lss_str* argv )
{
	cli_ctx		ctx;
	mv_log		log;
	mv_change*	ch = lss_null;
	lss_u32		count = 0;
	lss_cstr	arg = 2 < argc ? argv[ 2 ] : "";
	lss_str		endp = lss_null;
	unsigned long id;
	lss_i32		rc = 1;

	if( 'c' != arg[ 0 ] || '\0' == arg[ 1 ] || 0 == isdigit( (unsigned char)arg[ 1 ] ) )
	{
		fprintf( stderr, "사용법: myvcs show c<id>\n" );
		return 1;
	}
	id = strtoul( arg + 1, &endp, 10 );
	if( '\0' != *endp )
	{
		fprintf( stderr, "사용법: myvcs show c<id>\n" );
		return 1;
	}
	if( -1 == cli_open( &ctx, lss_false ) )
		return 1;
	if( -1 == log_load( ctx.repo, &log ) )
	{
		fprintf( stderr, "기록을 읽지 못했어요: %s\n", strerror( errno ) );
		repo_close( ctx.repo );
		return 1;
	}
	if( -1 == log_commit_changes( &log, (lss_u32)id, &ch, &count ) )
	{
		if( ENOENT == errno )
			fprintf( stderr, "커밋 %s을(를) 찾을 수 없어요\n", arg );
		else
			fprintf( stderr, "변경사항을 계산하지 못했어요: %s\n", strerror( errno ) );
	}
	else
	{
		if( 0 == count )
			puts( "변경사항이 없어요" );
		else
			cli_print_changes( ch, count );
		log_changes_free( ch, count );
		rc = 0;
	}
	log_free( &log );
	repo_close( ctx.repo );
	return rc;
}

static lss_i32 cmd_log( void )
{
	cli_ctx	ctx;
	mv_log	log;
	lss_u32	i;

	if( -1 == cli_open( &ctx, lss_false ) )
		return 1;
	if( -1 == log_load( ctx.repo, &log ) )
	{
		fprintf( stderr, "기록을 읽지 못했어요: %s\n", strerror( errno ) );
		repo_close( ctx.repo );
		return 1;
	}
	for( i = log.count; 0 < i; i-- )
	{
		const mv_entry* e = &log.entries[ i - 1 ];

		if( MV_ENTRY_COMMIT == e->kind )
		{
			char		tbuf[ 32 ];
			struct tm	tmv;
			time_t		t = (time_t)e->commit.time;

			tbuf[ 0 ] = '\0';
			if( lss_null != localtime_r( &t, &tmv ) )
				strftime( tbuf, sizeof tbuf, "%Y-%m-%d %H:%M", &tmv );
			printf( "c%u  %s  %s\n", (unsigned)e->commit.id, tbuf, e->commit.message );
		}
		else
			printf( "  #%u %s %s %.7s\n", (unsigned)e->snap.seq, cli_event_name( e->snap.event ),
				e->snap.path, e->snap.hash );
	}
	log_free( &log );
	repo_close( ctx.repo );
	return 0;
}

/// ---------------------------------------------------------------- commit

static lss_i32 cmd_commit( lss_i32 argc, lss_str* argv )
{
	cli_ctx		ctx;
	mv_log		log;
	mv_change*	ch = lss_null;
	lss_u32		count = 0;
	lss_u32		i;
	lss_u32		snaps = 0;
	lss_cstr	msg;
	lss_cstr	p;
	lss_bool	blank = lss_true;
	const mv_commit* last = lss_null;

	if( 4 != argc || 0 != strcmp( argv[ 2 ], "-m" ) )
	{
		fprintf( stderr, "사용법: myvcs commit -m <메시지>\n" );
		return 1;
	}
	msg = argv[ 3 ];
	for( p = msg; '\0' != *p; p++ )
		if( 0 == isspace( (unsigned char)*p ) )
			blank = lss_false;
	if( lss_true == blank )
	{
		fprintf( stderr, "커밋 메시지를 입력해 주세요\n" );
		return 1;
	}

	if( -1 == cli_open( &ctx, lss_true ) )
		return 1;
	if( -1 == log_load( ctx.repo, &log ) )
	{
		fprintf( stderr, "기록을 읽지 못했어요: %s\n", strerror( errno ) );
		repo_close( ctx.repo );
		return 1;
	}
	if( -1 == log_pending( &log, &ch, &count ) )
	{
		fprintf( stderr, "변경사항을 계산하지 못했어요: %s\n", strerror( errno ) );
		log_free( &log );
		repo_close( ctx.repo );
		return 1;
	}
	log_changes_free( ch, count );
	log_free( &log );
	if( 0 == count )
	{
		fprintf( stderr, "커밋할 변경사항이 없어요\n" );
		repo_close( ctx.repo );
		return 1;
	}

	if( -1 == log_append_commit( ctx.repo, msg, lss_false ) )
	{
		fprintf( stderr, "커밋하지 못했어요: %s\n", strerror( errno ) );
		repo_close( ctx.repo );
		return 1;
	}
	if( -1 == log_load( ctx.repo, &log ) )
	{
		fprintf( stderr, "기록을 읽지 못했어요: %s\n", strerror( errno ) );
		repo_close( ctx.repo );
		return 1;
	}
	for( i = log.count; 0 < i; i-- )
		if( MV_ENTRY_COMMIT == log.entries[ i - 1 ].kind )
		{
			last = &log.entries[ i - 1 ].commit;
			break;
		}
	if( lss_null == last )
	{
		fprintf( stderr, "커밋 기록을 찾을 수 없어요\n" );
		log_free( &log );
		repo_close( ctx.repo );
		return 1;
	}
	for( i = 0; i < log.count; i++ )
		if( MV_ENTRY_SNAPSHOT == log.entries[ i ].kind
			&& log.entries[ i ].snap.seq >= last->first_seq && log.entries[ i ].snap.seq <= last->last_seq )
			snaps++;
	printf( "커밋했어요: c%u (스냅샷 %u개)\n", (unsigned)last->id, (unsigned)snaps );
	log_free( &log );
	repo_close( ctx.repo );
	return 0;
}

/// ---------------------------------------------------------------- diff

/// diff <seq>: 그 스냅샷과 직전 버전 비교
static lss_i32 diff_seq( const cli_ctx* ctx, lss_u32 seq )
{
	mv_log			log;
	const mv_snapshot* snap;
	char			prev[ MV_HASH_LEN + 1 ];
	lss_str			abuf = lss_null;
	lss_str			bbuf = lss_null;
	lss_u64			alen = 0;
	lss_u64			blen = 0;
	lss_i32			rc = 1;

	if( -1 == log_load( ctx->repo, &log ) )
	{
		fprintf( stderr, "기록을 읽지 못했어요: %s\n", strerror( errno ) );
		return 1;
	}
	snap = log_find_snapshot( &log, seq );
	if( lss_null == snap )
	{
		fprintf( stderr, "스냅샷 #%u을(를) 찾을 수 없어요\n", (unsigned)seq );
		log_free( &log );
		return 1;
	}
	do
	{
		/// 이름 바꾸기는 옛 경로의 직전 버전과 비교한다(새 경로에는 그 전 기록이 없거나 다른 파일의 기록이다)
		lss_cstr prev_path = ( MV_EV_RENAME == snap->event && lss_null != snap->old_path ) ? snap->old_path : snap->path;

		if( -1 == log_prev_hash( &log, prev_path, seq, prev ) )
		{
			fprintf( stderr, "이전 버전을 찾지 못했어요: %s\n", strerror( errno ) );
			break;
		}
		if( -1 == cli_load_hash( ctx, prev, &abuf, &alen ) || -1 == cli_load_hash( ctx, snap->hash, &bbuf, &blen ) )
		{
			fprintf( stderr, "저장된 내용을 읽지 못했어요: %s\n", strerror( errno ) );
			break;
		}
		if( 0 == cli_print_diff( abuf, alen, bbuf, blen ) )
			rc = 0;
	} while( lss_false );
	free( abuf );
	free( bbuf );
	log_free( &log );
	return rc;
}

/// diff <path>: 마지막 커밋 대비 현재 디스크
static lss_i32 diff_path( const cli_ctx* ctx, lss_cstr rel )
{
	mv_log		log;
	mv_change*	ch = lss_null;
	lss_u32		count = 0;
	lss_u32		i;
	char		base[ MV_HASH_LEN + 1 ];
	char		apath[ PATH_MAX ];
	lss_str		abuf = lss_null;
	lss_str		bbuf = lss_null;
	lss_u64		alen = 0;
	lss_u64		blen = 0;
	lss_bool	found = lss_false;
	lss_i32		rc = 1;

	if( -1 == log_load( ctx->repo, &log ) )
	{
		fprintf( stderr, "기록을 읽지 못했어요: %s\n", strerror( errno ) );
		return 1;
	}
	if( -1 == log_pending( &log, &ch, &count ) )
	{
		fprintf( stderr, "변경사항을 계산하지 못했어요: %s\n", strerror( errno ) );
		log_free( &log );
		return 1;
	}
	base[ 0 ] = '\0';
	for( i = 0; i < count; i++ )
		if( 0 == strcmp( ch[ i ].path, rel ) )
		{
			snprintf( base, sizeof base, "%s", ch[ i ].base_hash );
			found = lss_true;
			break;
		}
	log_changes_free( ch, count );
	log_free( &log );
	if( lss_false == found )
	{
		puts( "변경사항이 없어요" );
		return 0;
	}

	do
	{
		if( -1 == repo_abs_path( ctx->repo, rel, apath, sizeof apath ) )
		{
			fprintf( stderr, "경로가 너무 길어요\n" );
			break;
		}
		if( -1 == cli_load_hash( ctx, base, &abuf, &alen ) )
		{
			fprintf( stderr, "저장된 내용을 읽지 못했어요: %s\n", strerror( errno ) );
			break;
		}
		if( -1 == cli_read_file( apath, &bbuf, &blen ) )
		{
			fprintf( stderr, "파일을 읽지 못했어요: %s\n", strerror( errno ) );
			break;
		}
		if( 0 == cli_print_diff( abuf, alen, bbuf, blen ) )
			rc = 0;
	} while( lss_false );
	free( abuf );
	free( bbuf );
	return rc;
}

static lss_i32 cmd_diff( lss_i32 argc, lss_str* argv )
{
	cli_ctx		ctx;
	lss_cstr	arg = 2 < argc ? argv[ 2 ] : "";
	lss_cstr	p;
	lss_bool	digits = '\0' != arg[ 0 ];
	lss_i32		rc;

	if( 3 != argc || '\0' == arg[ 0 ] )
	{
		fprintf( stderr, "사용법: myvcs diff <seq|경로>\n" );
		return 1;
	}
	for( p = arg; '\0' != *p; p++ )
		if( 0 == isdigit( (unsigned char)*p ) )
			digits = lss_false;

	if( -1 == cli_open( &ctx, lss_false ) )
		return 1;
	if( lss_true == digits )
	{
		unsigned long seq = strtoul( arg, lss_null, 10 );

		if( 0xFFFFFFFFUL < seq )
		{
			fprintf( stderr, "스냅샷 #%s을(를) 찾을 수 없어요\n", arg );
			rc = 1;
		}
		else
			rc = diff_seq( &ctx, (lss_u32)seq );
	}
	else
	{
		char rel[ PATH_MAX ];

		if( -1 == cli_rel_path( &ctx, arg, rel, sizeof rel ) )
		{
			fprintf( stderr, "저장소 밖의 경로예요: %s\n", arg );
			rc = 1;
		}
		else
			rc = diff_path( &ctx, rel );
	}
	repo_close( ctx.repo );
	return rc;
}

/// ---------------------------------------------------------------- restore

static lss_i32 cmd_restore( lss_i32 argc, lss_str* argv )
{
	cli_ctx		ctx;
	mv_ignore*	ig;
	char		rel[ PATH_MAX ];
	lss_cstr	p;
	unsigned long seq;
	lss_u32		backup = 0;
	lss_i32		ret;

	if( 4 != argc || '\0' == argv[ 3 ][ 0 ] )
	{
		fprintf( stderr, "사용법: myvcs restore <경로> <seq>\n" );
		return 1;
	}
	for( p = argv[ 3 ]; '\0' != *p; p++ )
		if( 0 == isdigit( (unsigned char)*p ) )
		{
			fprintf( stderr, "복원할 수 없는 버전이에요\n" );
			return 1;
		}
	seq = strtoul( argv[ 3 ], lss_null, 10 );
	if( 0xFFFFFFFFUL < seq )
	{
		fprintf( stderr, "복원할 수 없는 버전이에요\n" );
		return 1;
	}

	if( -1 == cli_open( &ctx, lss_true ) )
		return 1;
	if( -1 == cli_rel_path( &ctx, argv[ 2 ], rel, sizeof rel ) )
	{
		fprintf( stderr, "저장소 밖의 경로예요: %s\n", argv[ 2 ] );
		repo_close( ctx.repo );
		return 1;
	}
	ig = ignore_new( ctx.root );
	if( lss_null == ig )
	{
		fprintf( stderr, "복원하지 못했어요: %s\n", strerror( errno ) );
		repo_close( ctx.repo );
		return 1;
	}
	ret = restore_file( ctx.repo, ig, rel, (lss_u32)seq, &backup );
	if( -1 == ret )
	{
		if( EINVAL == errno )
			fprintf( stderr, "복원할 수 없는 버전이에요\n" );
		else
			fprintf( stderr, "복원하지 못했어요: %s\n", strerror( errno ) );
	}
	else
		printf( "복원했어요. 되돌리려면: myvcs restore %s %u\n", rel, (unsigned)backup );
	ignore_free( ig );
	repo_close( ctx.repo );
	return -1 == ret ? 1 : 0;
}

/// ---------------------------------------------------------------- main

int main( int argc, char* argv[] )
{
	setvbuf( stdout, lss_null, _IOLBF, 0 );

	if( 2 > argc )
	{
		cli_usage();
		return 1;
	}
	if( 0 == strcmp( argv[ 1 ], "init" ) )
		return cmd_init( argc, argv );
	if( 0 == strcmp( argv[ 1 ], "watch" ) )
		return cmd_watch();
	if( 0 == strcmp( argv[ 1 ], "status" ) )
		return cmd_status();
	if( 0 == strcmp( argv[ 1 ], "log" ) )
		return cmd_log();
	if( 0 == strcmp( argv[ 1 ], "commit" ) )
		return cmd_commit( argc, argv );
	if( 0 == strcmp( argv[ 1 ], "show" ) )
		return cmd_show( argc, argv );
	if( 0 == strcmp( argv[ 1 ], "diff" ) )
		return cmd_diff( argc, argv );
	if( 0 == strcmp( argv[ 1 ], "restore" ) )
		return cmd_restore( argc, argv );
	cli_usage();
	return 1;
}
