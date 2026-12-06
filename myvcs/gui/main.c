/// 앱 수명 주기와 코어 연결: 저장소 열기·닫기, inotify fd 를 GLib 메인 루프에 붙이기, 종료 처리
#define G_LOG_DOMAIN "myvcs"

#include <errno.h>
#include <signal.h>
#include <stdint.h>

#include <adwaita.h>
#include <glib-unix.h>

#include "app.h"
#include "recent.h"

typedef struct gv_refresher
{
	gv_refresh_fn	fn;
	lss_ptr			ud;
} gv_refresher;

/// ---- 화면 갱신 ----

void gv_app_add_refresh( gv_app* a, gv_refresh_fn fn, lss_ptr ud )
{
	gv_refresher r = { fn, ud };

	if( lss_null != a && lss_null != fn )
		g_array_append_val( a->refreshers, r );
}

void gv_app_refresh( gv_app* a )
{
	guint i;

	if( lss_null == a )
		return;
	if( lss_null != a->model && -1 == gv_model_reload( a->model ) )
		gv_app_warn( a, "기록을 다시 읽지 못했어요" );
	for( i = 0; i < a->refreshers->len; i++ )
	{
		const gv_refresher* r = &g_array_index( a->refreshers, gv_refresher, i );

		r->fn( a, r->ud );
	}
}

static gboolean gv_on_refresh_idle( lss_ptr ud )
{
	gv_app* a = ud;

	a->refresh_idle = 0;
	gv_app_refresh( a );
	return G_SOURCE_REMOVE;
}

/// 스냅샷이 여러 개 연달아 와도 화면 갱신은 한 번만 한다
static void gv_schedule_refresh( gv_app* a )
{
	if( 0 == a->refresh_idle )
		a->refresh_idle = g_idle_add( gv_on_refresh_idle, a );
}

/// ---- 코어 콜백과 메인 루프 연결 ----

/// snap 의 문자열은 콜백 안에서만 유효. 여기서는 restore_file, log_append_commit 을 부르지 않는다
static void gv_on_snapshot( const mv_snapshot* snap, lss_ptr ud )
{
	gv_app* a = ud;

	g_debug( "snapshot #%u %s %s%s", snap->seq, gv_event_label( snap->event ), snap->path,
		lss_true == a->starting ? " (offline)" : "" );
	if( lss_true == a->starting )
	{
		gv_model_mark_offline( a->model, snap->seq );	/// 앱이 꺼진 동안 바뀐 파일
		return;											/// 열기가 끝나면 한 번에 갱신한다
	}
	gv_schedule_refresh( a );
}

static void gv_on_watch_error( lss_cstr message, lss_ptr ud )
{
	gv_app_warn( ud, message );
}

static gboolean gv_on_flush( lss_ptr ud );

/// 디바운스 마감 타이머를 다시 건다. 대기 중인 경로가 없으면 타이머도 없다
static void gv_reschedule_flush( gv_app* a )
{
	lss_i32 to;

	if( 0 != a->flush_src )
	{
		g_source_remove( a->flush_src );
		a->flush_src = 0;
	}
	if( lss_null == a->watcher )
		return;
	to = watch_timeout_ms( a->watcher, mv_now_ms( ) );
	if( 0 <= to )
		a->flush_src = g_timeout_add( (guint)to, gv_on_flush, a );
}

static gboolean gv_on_flush( lss_ptr ud )
{
	gv_app* a = ud;

	a->flush_src = 0;									/// G_SOURCE_REMOVE 로 끝나는 소스
	if( -1 == watch_flush( a->watcher, mv_now_ms( ) ) )
		gv_app_warn( a, "변경을 기록하지 못했어요" );
	gv_reschedule_flush( a );
	return G_SOURCE_REMOVE;
}

static gboolean gv_on_inotify( lss_i32 fd, GIOCondition cond, lss_ptr ud )
{
	gv_app* a = ud;

	( void )fd;
	( void )cond;
	if( -1 == watch_handle_events( a->watcher, mv_now_ms( ) ) )
		gv_app_warn( a, "변경 감지 중 문제가 생겼어요" );
	gv_reschedule_flush( a );
	return G_SOURCE_CONTINUE;
}

/// ---- 저장소 열기, 닫기 ----

static void gv_show_open_error( gv_app* a, lss_i32 err )
{
	lss_str msg;

	switch( err )
	{
	case EWOULDBLOCK:
		gv_window_show_error( a, "다른 myvcs가 이 저장소를 쓰고 있어요",
			"터미널에서 실행 중인 myvcs watch를 멈춘 뒤 다시 시도해 주세요", lss_true );
		return;
	case ENOENT:
		gv_window_show_error( a, "이 폴더에는 저장소가 없어요", "다른 폴더를 골라 주세요", lss_false );
		return;
	}
	msg = gv_errno_message( err );
	gv_window_show_error( a, "저장소를 열지 못했어요", msg, lss_true );
	g_free( msg );
}

lss_i32 gv_app_open_repo( gv_app* a, lss_cstr root )
{
	mv_callbacks	cb;
	lss_str			msg;
	lss_i32			err;

	do
	{
		if( lss_null != a && lss_null != root && '\0' != root[ 0 ] )
			break;
		errno = EINVAL;
		return -1;
	} while( lss_false );

	gv_app_close_repo( a );
	if( lss_null != a->warn_banner )
		adw_banner_set_revealed( a->warn_banner, FALSE );	/// 이전 폴더의 경고는 지운다
	{
		lss_str keep = g_strdup( root );				/// root 가 a->root 자신일 수도 있다

		g_free( a->root );
		a->root = keep;
	}

	a->model = gv_model_open( a->root, lss_true );
	if( lss_null == a->model )
	{
		err = errno;
		gv_folder_button_update( a );
		gv_show_open_error( a, err );
		errno = err;
		return -1;
	}

	cb.on_snapshot = gv_on_snapshot;
	cb.on_error = gv_on_watch_error;
	cb.ud = a;
	a->starting = lss_true;								/// 시작 스캔의 스냅샷은 "앱이 꺼진 동안" 묶음
	a->watcher = watch_start( gv_model_repo( a->model ), &cb );
	a->starting = lss_false;
	if( lss_null == a->watcher )
	{
		err = errno;
		gv_model_close( a->model );
		a->model = lss_null;
		gv_folder_button_update( a );
		msg = gv_errno_message( err );
		gv_window_show_error( a, "변경 감시를 시작하지 못했어요", msg, lss_true );
		g_free( msg );
		errno = err;
		return -1;
	}
	a->fd_src = g_unix_fd_add( watch_fd( a->watcher ), G_IO_IN, gv_on_inotify, a );
	gv_reschedule_flush( a );

	gv_window_show_page( a, GV_PAGE_MAIN );
	adw_window_title_set_subtitle( a->title, gv_model_root( a->model ) );
	g_debug( "opened %s (watching %u folders)", gv_model_root( a->model ), watch_dir_count( a->watcher ) );
	if( lss_true == repo_on_remote_fs( gv_model_root( a->model ) ) )
		gv_app_warn( a, "이 폴더는 Windows 드라이브 또는 VirtualBox 공유 폴더라 변경을 감지하지 못할 수 있어요" );
	if( -1 == gv_recent_push( a->recent_path, gv_model_root( a->model ) ) )
		g_warning( "최근 폴더를 저장하지 못했어요: %s", g_strerror( errno ) );
	gv_folder_button_update( a );
	gv_app_refresh( a );
	return 0;
}

void gv_app_close_repo( gv_app* a )
{
	if( lss_null == a )
		return;
	if( 0 != a->fd_src )
		g_source_remove( a->fd_src );
	if( 0 != a->flush_src )
		g_source_remove( a->flush_src );
	if( 0 != a->refresh_idle )
		g_source_remove( a->refresh_idle );
	a->fd_src = a->flush_src = a->refresh_idle = 0;

	if( lss_null != a->watcher )
	{
		/// 아직 읽지 않은 이벤트와 디바운스 대기 중인 변경도 버리지 않고 기록한다
		watch_handle_events( a->watcher, mv_now_ms( ) );
		if( -1 == watch_flush( a->watcher, INT64_MAX ) )
			g_warning( "남은 변경을 기록하지 못했어요: %s", g_strerror( errno ) );
		watch_stop( a->watcher );
		a->watcher = lss_null;
	}
	if( lss_null != a->model )
	{
		g_debug( "closed %s", gv_model_root( a->model ) );
		gv_model_close( a->model );
		a->model = lss_null;
	}
}

/// ---- 앱 수명 주기 ----

/// 개발용: MYVCS_SCREENSHOT=<png 경로> 로 실행하면 MYVCS_SCREENSHOT_DELAY(ms, 기본 1500) 뒤
/// 창을 PNG 로 저장하고 종료한다. 화면을 사람 눈 없이 확인하는 데 쓴다
static gboolean gv_on_screenshot( lss_ptr ud )
{
	gv_app*				a = ud;
	lss_cstr			path = g_getenv( "MYVCS_SCREENSHOT" );
	GdkPaintable*		paintable;
	GtkSnapshot*		snap;
	GskRenderNode*		node;
	GdkTexture*			tex;
	lss_i32				w;
	lss_i32				h;

	w = gtk_widget_get_width( GTK_WIDGET( a->win ) );
	if( lss_null == path )
		return G_SOURCE_REMOVE;
	h = gtk_widget_get_height( GTK_WIDGET( a->win ) );
	paintable = gtk_widget_paintable_new( GTK_WIDGET( a->win ) );
	snap = gtk_snapshot_new( );
	gdk_paintable_snapshot( paintable, GDK_SNAPSHOT( snap ), w, h );
	node = gtk_snapshot_free_to_node( snap );
	if( lss_null != node )
	{
		tex = gsk_renderer_render_texture( gtk_native_get_renderer( GTK_NATIVE( a->win ) ), node, lss_null );
		g_debug( "screenshot %dx%d -> %s (%s)", w, h, path,
			gdk_texture_save_to_png( tex, path ) ? "ok" : "failed" );
		g_object_unref( tex );
		gsk_render_node_unref( node );
	}
	g_object_unref( paintable );
	g_application_quit( G_APPLICATION( a->app ) );
	return G_SOURCE_REMOVE;
}

/// 스크린샷 전에 MYVCS_SCREENSHOT_TAB(timeline/commits/changes) 탭으로 바꾼다
static gboolean gv_on_screenshot_prepare( lss_ptr ud )
{
	gv_app*		a = ud;
	lss_cstr	tab = g_getenv( "MYVCS_SCREENSHOT_TAB" );

	if( lss_null != tab && lss_null != a->views )
		adw_view_stack_set_visible_child_name( a->views, tab );
	gv_dialogs_debug( a );
	return G_SOURCE_REMOVE;
}

static void gv_ensure_window( gv_app* a )
{
	lss_cstr shot;

	if( lss_null != a->win )
		return;
	gv_start_install_actions( a );						/// 폴더 메뉴가 액션 상태를 보므로 창보다 먼저
	gv_window_build( a );

	shot = g_getenv( "MYVCS_SCREENSHOT" );
	if( lss_null != shot && '\0' != shot[ 0 ] )
	{
		lss_cstr	delay = g_getenv( "MYVCS_SCREENSHOT_DELAY" );
		guint		ms = lss_null != delay ? (guint)g_ascii_strtoull( delay, lss_null, 10 ) : 1500;

		g_timeout_add( ms, gv_on_screenshot, a );
		g_timeout_add( ms / 2, gv_on_screenshot_prepare, a );
	}
}

static void gv_on_activate( GApplication* app, lss_ptr ud )
{
	gv_app* a = ud;

	( void )app;
	gv_ensure_window( a );
	gtk_window_present( a->win );
}

/// myvcs-gui <폴더> 로 실행하면 그 폴더를 바로 연다 (저장소가 없으면 새로 시작할지 묻는다)
static void gv_on_open( GApplication* app, GFile** files, gint n, lss_cstr hint, lss_ptr ud )
{
	gv_app*	a = ud;
	lss_str	path;

	( void )app;
	( void )hint;
	gv_ensure_window( a );
	gtk_window_present( a->win );
	if( 0 >= n )
		return;
	path = g_file_get_path( files[ 0 ] );
	if( lss_null != path )
		gv_app_choose_folder( a, path );
	g_free( path );
}

static void gv_on_shutdown( GApplication* app, lss_ptr ud )
{
	( void )app;
	gv_app_close_repo( ud );
}

static gboolean gv_on_quit_signal( lss_ptr ud )
{
	gv_app* a = ud;

	g_debug( "quit signal" );
	g_application_quit( G_APPLICATION( a->app ) );
	return G_SOURCE_CONTINUE;
}

lss_i32 main( lss_i32 argc, lss_str* argv )
{
	gv_app	a = { 0 };
	lss_i32	ret;

	a.refreshers = g_array_new( FALSE, FALSE, sizeof( gv_refresher ) );
	/// 가변 인자의 끝 표시는 포인터여야 한다: lss_null 은 정수 0 이라 NULL 을 쓴다
	a.recent_path = g_build_filename( g_get_user_config_dir( ), "myvcs", "recent.ini", NULL );
	/// 저장소마다 잠금이 따로 있으므로 실행마다 독립된 앱으로 둔다 (D-Bus 단일 인스턴스 사용 안 함)
	/// style.css 는 AdwApplication 이 리소스 기본 경로(앱 id 에서 유도)에서 자동으로 로드한다
	a.app = adw_application_new( GV_APP_ID, G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE );
	g_signal_connect( a.app, "activate", G_CALLBACK( gv_on_activate ), &a );
	g_signal_connect( a.app, "open", G_CALLBACK( gv_on_open ), &a );
	g_signal_connect( a.app, "shutdown", G_CALLBACK( gv_on_shutdown ), &a );
	g_unix_signal_add( SIGINT, gv_on_quit_signal, &a );
	g_unix_signal_add( SIGTERM, gv_on_quit_signal, &a );

	ret = g_application_run( G_APPLICATION( a.app ), argc, argv );

	gv_app_close_repo( &a );
	g_object_unref( a.app );
	g_array_free( a.refreshers, TRUE );
	g_free( a.root );
	g_free( a.recent_path );
	return ret;
}
