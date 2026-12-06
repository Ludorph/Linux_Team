/// 커밋 창, 복원 확인 창, 복원 실행 취소 토스트
#define G_LOG_DOMAIN "myvcs"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>

#include "app.h"

#define GV_UNDO_TIMEOUT_S	10

/// 대기 중인 디바운스와 아직 읽지 않은 이벤트를 먼저 기록한다 (복원 직전의 내용도 백업에 들어가게)
static void gv_flush_pending( gv_app* a )
{
	if( lss_null == a->watcher )
		return;
	watch_handle_events( a->watcher, mv_now_ms( ) );
	watch_flush( a->watcher, INT64_MAX );
}

/// ---- 커밋 창 ----
/// AdwAlertDialog 는 응답하면 바로 닫혀서 "빈 메시지면 창 안에 안내" 를 할 수 없다. AdwDialog 로 직접 만든다

typedef struct gv_commit_dlg
{
	gv_app*		a;
	AdwDialog*	dialog;
	GtkEntry*	entry;
	GtkLabel*	error;
} gv_commit_dlg;

static gv_commit_dlg* g_commit_dlg = lss_null;		/// 열려 있는 커밋 창 (개발용 자동 조작에서 쓴다)

static void gv_commit_show_error( gv_commit_dlg* c, lss_cstr text )
{
	gtk_label_set_text( c->error, text );
	gtk_widget_set_opacity( GTK_WIDGET( c->error ), 1.0 );
	gtk_widget_add_css_class( GTK_WIDGET( c->entry ), "error" );
	gtk_widget_grab_focus( GTK_WIDGET( c->entry ) );
}

static void gv_commit_submit( gv_commit_dlg* c )
{
	gv_app*		a = c->a;
	lss_i32		id;
	lss_i32		err;
	lss_str		text;

	if( lss_null == a->model )
		return;
	id = gv_commit( a->model, a->watcher, gtk_editable_get_text( GTK_EDITABLE( c->entry ) ) );
	err = errno;
	if( -1 == id && EINVAL == err )
	{
		g_debug( "commit dialog: empty message" );
		gv_commit_show_error( c, "커밋 메시지를 입력해 주세요" );
		return;
	}
	if( -1 == id && ENOENT == err )
	{
		adw_dialog_close( c->dialog );
		gv_app_toast( a, "커밋할 변경사항이 없어요" );
		gv_app_refresh( a );
		return;
	}
	if( -1 == id )
	{
		text = gv_errno_message( err );
		g_debug( "commit dialog: failed (%s)", text );
		gv_commit_show_error( c, text );
		g_free( text );
		return;
	}

	adw_dialog_close( c->dialog );
	text = g_strdup_printf( "커밋했어요: c%d", id );
	gv_app_toast( a, text );
	g_free( text );
	gv_app_refresh( a );
}

static void gv_on_commit_activate( GtkEntry* entry, lss_ptr ud )
{
	( void )entry;
	gv_commit_submit( ud );
}

static void gv_on_commit_clicked( GtkButton* btn, lss_ptr ud )
{
	( void )btn;
	gv_commit_submit( ud );
}

static void gv_on_commit_cancel( GtkButton* btn, lss_ptr ud )
{
	gv_commit_dlg* c = ud;

	( void )btn;
	adw_dialog_close( c->dialog );
}

/// 다시 입력하기 시작하면 안내를 지운다
static void gv_on_commit_changed( GtkEditable* e, lss_ptr ud )
{
	gv_commit_dlg* c = ud;

	( void )e;
	gtk_widget_set_opacity( GTK_WIDGET( c->error ), 0.0 );
	gtk_widget_remove_css_class( GTK_WIDGET( c->entry ), "error" );
}

static void gv_on_commit_closed( AdwDialog* dialog, lss_ptr ud )
{
	( void )dialog;
	if( g_commit_dlg == ud )
		g_commit_dlg = lss_null;
}

void gv_dialog_commit( gv_app* a )
{
	gv_commit_dlg*	c;
	GtkWidget*		box;
	GtkWidget*		w;
	GtkWidget*		buttons;
	GtkWidget*		ok;
	lss_str			desc;
	gv_summary		s;

	if( lss_null == a || lss_null == a->model )
		return;
	if( lss_null != g_commit_dlg )
		return;										/// 이미 열려 있다
	/// 저장 직후(이벤트를 아직 읽지 않았거나 디바운스 대기 중) 누른 경우에도 "변경 없음" 이 되지 않게 먼저 기록한다
	gv_flush_pending( a );
	gv_app_refresh( a );
	s = gv_model_summary( a->model );
	if( 0 == s.changed )								/// 고쳤다가 되돌려서 바뀐 파일이 없는 경우도 포함
	{
		gv_app_toast( a, "커밋할 변경사항이 없어요" );
		return;
	}

	c = g_new0( gv_commit_dlg, 1 );
	c->a = a;
	c->dialog = adw_dialog_new( );
	adw_dialog_set_title( c->dialog, "커밋하기" );
	adw_dialog_set_content_width( c->dialog, 440 );
	g_object_set_data_full( G_OBJECT( c->dialog ), "gv-commit", c, g_free );
	g_signal_connect( c->dialog, "closed", G_CALLBACK( gv_on_commit_closed ), c );

	box = gtk_box_new( GTK_ORIENTATION_VERTICAL, 8 );
	gtk_widget_add_css_class( box, "commit-dialog" );

	w = gtk_label_new( "커밋하기" );
	gtk_widget_add_css_class( w, "title-2" );
	gtk_box_append( GTK_BOX( box ), w );

	desc = g_strdup_printf( "바뀐 파일 %u개, 스냅샷 %u개를 하나의 커밋으로 묶어요", s.changed, s.pending );
	w = gtk_label_new( desc );
	/// 줄바꿈 라벨은 AdwDialog 안에서 높이 측정 경고(min > natural)를 낸다. 한 줄 문구라 줄바꿈을 끈다
	gtk_label_set_ellipsize( GTK_LABEL( w ), PANGO_ELLIPSIZE_END );
	gtk_widget_add_css_class( w, "dim-label" );
	gtk_box_append( GTK_BOX( box ), w );
	g_free( desc );

	w = gtk_entry_new( );
	c->entry = GTK_ENTRY( w );
	gtk_entry_set_placeholder_text( c->entry, "무엇을 바꿨나요?" );
	gtk_widget_set_margin_top( w, 10 );
	g_signal_connect( w, "activate", G_CALLBACK( gv_on_commit_activate ), c );
	g_signal_connect( w, "changed", G_CALLBACK( gv_on_commit_changed ), c );
	gtk_box_append( GTK_BOX( box ), w );

	/// 안내 줄은 처음부터 자리를 잡아 두고 투명도로만 보인다.
	/// 보이기/숨기기로 높이가 바뀌면 AdwDialog 가 높이 측정 경고(min > natural)를 낸다
	w = gtk_label_new( "커밋 메시지를 입력해 주세요" );
	c->error = GTK_LABEL( w );
	gtk_label_set_xalign( c->error, 0 );
	gtk_widget_add_css_class( w, "error" );
	gtk_widget_add_css_class( w, "caption" );
	gtk_widget_set_opacity( w, 0.0 );
	gtk_box_append( GTK_BOX( box ), w );

	buttons = gtk_box_new( GTK_ORIENTATION_HORIZONTAL, 12 );
	gtk_box_set_homogeneous( GTK_BOX( buttons ), TRUE );
	gtk_widget_set_margin_top( buttons, 14 );
	w = gtk_button_new_with_label( "취소" );
	gtk_widget_add_css_class( w, "pill" );
	g_signal_connect( w, "clicked", G_CALLBACK( gv_on_commit_cancel ), c );
	gtk_box_append( GTK_BOX( buttons ), w );
	ok = gtk_button_new_with_label( "커밋하기" );
	gtk_widget_add_css_class( ok, "pill" );
	gtk_widget_add_css_class( ok, "suggested-action" );
	g_signal_connect( ok, "clicked", G_CALLBACK( gv_on_commit_clicked ), c );
	gtk_box_append( GTK_BOX( buttons ), ok );
	gtk_box_append( GTK_BOX( box ), buttons );

	adw_dialog_set_child( c->dialog, box );
	adw_dialog_set_focus( c->dialog, GTK_WIDGET( c->entry ) );
	g_commit_dlg = c;
	g_debug( "commit dialog: open (changed %u, pending %u)", s.changed, s.pending );
	adw_dialog_present( c->dialog, GTK_WIDGET( a->win ) );
}

/// ---- 복원 ----

typedef struct gv_restore_req
{
	gv_app*		a;
	lss_str		root;		/// 다른 저장소로 바뀌었으면 실행 취소하지 않는다 (모델 주소는 다시 열면 재사용될 수 있어 경로로 비교)
	lss_str		path;
	lss_u32		seq;		/// 복원: 대상 버전, 실행 취소 토스트: 백업 seq
} gv_restore_req;

static AdwToast* g_last_undo = lss_null;			/// 개발용 자동 조작에서 "실행 취소" 를 누른다

static gv_restore_req* gv_req_new( gv_app* a, lss_cstr path, lss_u32 seq )
{
	gv_restore_req* r = g_new0( gv_restore_req, 1 );

	r->a = a;
	r->root = g_strdup( gv_model_root( a->model ) );
	r->path = g_strdup( path );
	r->seq = seq;
	return r;
}

static void gv_req_free( lss_ptr p )
{
	gv_restore_req* r = p;

	g_free( r->root );
	g_free( r->path );
	g_free( r );
}

/// 요청을 만든 저장소가 지금도 열려 있는가
static lss_bool gv_req_same_repo( const gv_restore_req* r )
{
	if( lss_null == r->a->model )
		return lss_false;
	return 0 == g_strcmp0( r->root, gv_model_root( r->a->model ) ) ? lss_true : lss_false;
}

static void gv_on_undo_dismissed( AdwToast* toast, lss_ptr ud )
{
	( void )ud;
	if( g_last_undo == toast )
		g_last_undo = lss_null;
}

static void gv_on_undo( AdwToast* toast, lss_ptr ud )
{
	gv_restore_req*	r = ud;
	gv_app*			a = r->a;
	lss_str			msg;

	( void )toast;
	if( lss_false == gv_req_same_repo( r ) )
		return;
	gv_flush_pending( a );
	if( -1 == gv_restore( a->model, r->path, r->seq, lss_null ) )
	{
		msg = gv_errno_message( errno );
		gv_app_toast( a, msg );
		g_free( msg );
	}
	else
	{
		g_debug( "undo: %s -> #%u", r->path, r->seq );
		gv_app_toast( a, "되돌렸어요" );
	}
	gv_app_refresh( a );
}

/// 확인한 뒤 실제로 복원한다. 성공하면 "실행 취소" 버튼이 있는 토스트
static void gv_do_restore( gv_app* a, lss_cstr path, lss_u32 seq )
{
	lss_u32			backup = 0;
	lss_str			msg;
	lss_str			base;
	AdwToast*		toast;

	if( lss_null == a->model )
		return;
	gv_flush_pending( a );
	if( -1 == gv_restore( a->model, path, seq, &backup ) )
	{
		msg = gv_errno_message( errno );
		g_debug( "restore: %s #%u failed (%s)", path, seq, msg );
		gv_app_toast( a, msg );
		g_free( msg );
		gv_app_refresh( a );
		return;
	}
	g_debug( "restore: %s -> #%u (backup #%u)", path, seq, backup );

	base = g_path_get_basename( path );
	msg = g_strdup_printf( "%s 파일을 복원했어요", base );
	toast = adw_toast_new( msg );
	adw_toast_set_button_label( toast, "실행 취소" );
	adw_toast_set_timeout( toast, GV_UNDO_TIMEOUT_S );
	g_object_set_data_full( G_OBJECT( toast ), "gv-undo", gv_req_new( a, path, backup ), gv_req_free );
	g_signal_connect( toast, "button-clicked", G_CALLBACK( gv_on_undo ),
		g_object_get_data( G_OBJECT( toast ), "gv-undo" ) );
	g_signal_connect( toast, "dismissed", G_CALLBACK( gv_on_undo_dismissed ), lss_null );
	g_last_undo = toast;
	adw_toast_overlay_add_toast( a->toasts, toast );		/// 오버레이가 참조를 가져간다
	g_free( msg );
	g_free( base );
	gv_app_refresh( a );
}

static void gv_on_restore_response( AdwAlertDialog* dialog, lss_cstr response, lss_ptr ud )
{
	gv_restore_req* r = ud;

	( void )dialog;
	if( 0 != g_strcmp0( response, "restore" ) || lss_false == gv_req_same_repo( r ) )
		return;
	gv_do_restore( r->a, r->path, r->seq );
}

void gv_dialog_restore( gv_app* a, lss_cstr path, lss_u32 seq )
{
	const mv_snapshot*	s;
	AdwDialog*			dlg;
	lss_bool			deletes;
	lss_str				base;
	lss_str				when;
	lss_str				heading;
	lss_str				body;

	if( lss_null == a || lss_null == a->model || lss_null == path )
		return;
	s = gv_model_snapshot( a->model, seq );
	if( lss_null == s )
	{
		gv_app_toast( a, "이 버전을 찾지 못했어요" );
		return;
	}
	deletes = 0 == strcmp( s->hash, "-" ) ? lss_true : lss_false;
	/// 지금 파일이 이미 그 버전과 같으면 복원해도 아무 일도 일어나지 않는다 (코어도 기록을 남기지 않음).
	/// 확인 창 대신 바로 알려 준다. 기록되지 않은 저장이 있을 수 있으니 먼저 기록한 뒤 비교한다
	gv_flush_pending( a );
	{
		lss_cstr cur = log_state_hash( gv_model_repo( a->model ), path );

		if( lss_null == cur ? lss_true == deletes : 0 == strcmp( cur, s->hash ) )
		{
			g_debug( "restore dialog: %s #%u already same", path, seq );
			gv_app_toast( a, lss_true == deletes ? "지금도 파일이 없어요" : "지금 파일이 이미 이 버전과 같아요" );
			return;
		}
	}
	base = g_path_get_basename( path );
	when = gv_format_moment( s->time, g_get_real_time( ) / G_USEC_PER_SEC );

	/// "파일을" 로 쓰면 파일 이름의 받침에 따라 을/를 을 고를 필요가 없다
	heading = g_strdup_printf( "%s 파일을 이 버전으로 되돌릴까요?", base );
	if( lss_true == deletes )
		body = g_strdup_printf( "이 버전(#%u, %s)에서는 파일이 없었어요. 복원하면 %s 파일이 삭제돼요.\n"
			"지금 내용은 따로 기록해 두니 실행 취소할 수 있어요.", seq, when, base );
	else
		body = g_strdup_printf( "%s 버전(#%u)으로 바뀌어요.\n"
			"지금 내용은 따로 기록해 두니 실행 취소할 수 있어요.", when, seq );

	dlg = adw_alert_dialog_new( heading, body );
	adw_alert_dialog_add_responses( ADW_ALERT_DIALOG( dlg ), "cancel", "취소", "restore", "복원하기", NULL );
	adw_alert_dialog_set_response_appearance( ADW_ALERT_DIALOG( dlg ), "restore",
		lss_true == deletes ? ADW_RESPONSE_DESTRUCTIVE : ADW_RESPONSE_SUGGESTED );
	/// 파일이 지워지는 복원은 Enter 로 바로 실행되지 않게 기본 응답을 "취소" 로 둔다
	adw_alert_dialog_set_default_response( ADW_ALERT_DIALOG( dlg ), lss_true == deletes ? "cancel" : "restore" );
	adw_alert_dialog_set_close_response( ADW_ALERT_DIALOG( dlg ), "cancel" );
	g_object_set_data_full( G_OBJECT( dlg ), "gv-restore", gv_req_new( a, path, seq ), gv_req_free );
	g_signal_connect( dlg, "response", G_CALLBACK( gv_on_restore_response ),
		g_object_get_data( G_OBJECT( dlg ), "gv-restore" ) );
	g_debug( "restore dialog: %s #%u%s", path, seq, lss_true == deletes ? " (deletes)" : "" );
	adw_dialog_present( dlg, GTK_WIDGET( a->win ) );

	g_free( base );
	g_free( when );
	g_free( heading );
	g_free( body );
}

/// ---- 개발용 자동 조작 (스크립트 확인용) ----
/// MYVCS_DEBUG_ACTION=
///   commit                    커밋 창 열기
///   commit-empty              열고 빈 메시지로 커밋 → 안내 문구
///   commit=<메시지>            열고 그 메시지로 커밋
///   save-commit=<파일>=<메시지> 파일 끝에 한 줄 쓰고 이벤트를 읽기 전에 바로 커밋 (저장 직후 커밋)
///   restore=<seq>             복원 확인 창 열기
///   restore!=<seq>            확인 없이 복원 (실행 취소 토스트)
///   undo=<seq>                복원한 뒤 "실행 취소" 누르기

static lss_cstr gv_action_arg( lss_cstr action, lss_cstr name )
{
	gsize n = strlen( name );

	if( 0 == strncmp( action, name, n ) && '=' == action[ n ] )
		return action + n + 1;
	return lss_null;
}

static lss_cstr gv_seq_path( gv_app* a, lss_cstr arg, lss_u32* seq )
{
	const mv_snapshot* s;

	*seq = (lss_u32)g_ascii_strtoull( arg, lss_null, 10 );
	s = gv_model_snapshot( a->model, *seq );
	return lss_null != s ? s->path : lss_null;
}

void gv_dialogs_debug( gv_app* a )
{
	lss_cstr	action = g_getenv( "MYVCS_DEBUG_ACTION" );
	lss_cstr	arg;
	lss_cstr	path;
	lss_u32		seq;

	if( lss_null == action || lss_null == a->model )
		return;
	g_debug( "debug action: %s", action );

	if( lss_null != ( arg = gv_action_arg( action, "stall" ) ) )
	{
		/// 메인 루프를 멈춰 inotify 큐를 넘치게 한다 (넘침 → 전체 재확인 → 화면 갱신 확인용)
		g_usleep( (gulong)g_ascii_strtoull( arg, lss_null, 10 ) * 1000 );
		g_debug( "stall: resumed" );
	}
	else if( 0 == strcmp( action, "shortcuts" ) )
	{
		GtkShortcutsWindow* help = gtk_application_window_get_help_overlay( GTK_APPLICATION_WINDOW( a->win ) );

		g_debug( "shortcuts window: %s", lss_null != help ? "found" : "missing" );
		gtk_widget_activate_action( GTK_WIDGET( a->win ), "win.show-help-overlay", lss_null );
	}
	else if( lss_null != ( arg = gv_action_arg( action, "tab" ) ) )
	{
		g_action_group_activate_action( G_ACTION_GROUP( a->app ), "tab", g_variant_new_string( arg ) );
		g_debug( "tab now: %s", adw_view_stack_get_visible_child_name( a->views ) );
	}
	else if( 0 == strcmp( action, "commit" ) )
		gv_dialog_commit( a );
	else if( 0 == strcmp( action, "commit-empty" ) )
	{
		gv_dialog_commit( a );
		if( lss_null != g_commit_dlg )
			gv_commit_submit( g_commit_dlg );
	}
	else if( lss_null != ( arg = gv_action_arg( action, "commit" ) ) )
	{
		gv_dialog_commit( a );
		if( lss_null != g_commit_dlg )
		{
			gtk_editable_set_text( GTK_EDITABLE( g_commit_dlg->entry ), arg );
			gv_commit_submit( g_commit_dlg );
		}
	}
	else if( lss_null != ( arg = gv_action_arg( action, "save-commit" ) ) )
	{
		lss_cstr	eq = strchr( arg, '=' );
		lss_str		rel = lss_null != eq ? g_strndup( arg, (gsize)( eq - arg ) ) : lss_null;
		lss_str		full = lss_null != rel ? g_build_filename( gv_model_root( a->model ), rel, NULL ) : lss_null;
		FILE*		fp = lss_null != full ? fopen( full, "a" ) : lss_null;

		if( lss_null != fp )
		{
			fputs( "saved right before commit\n", fp );
			fclose( fp );
			gv_dialog_commit( a );					/// 이벤트를 읽기 전이어도 창이 열려야 한다
			if( lss_null != g_commit_dlg )
			{
				gtk_editable_set_text( GTK_EDITABLE( g_commit_dlg->entry ), eq + 1 );
				gv_commit_submit( g_commit_dlg );
			}
		}
		g_free( rel );
		g_free( full );
	}
	else if( lss_null != ( arg = gv_action_arg( action, "restore" ) ) )
	{
		if( lss_null != ( path = gv_seq_path( a, arg, &seq ) ) )
			gv_dialog_restore( a, path, seq );
	}
	else if( lss_null != ( arg = gv_action_arg( action, "restore!" ) ) )
	{
		if( lss_null != ( path = gv_seq_path( a, arg, &seq ) ) )
		{
			lss_str p = g_strdup( path );			/// 복원 뒤 reload 로 path 가 사라진다

			gv_do_restore( a, p, seq );
			g_free( p );
		}
	}
	else if( lss_null != ( arg = gv_action_arg( action, "undo" ) ) )
	{
		if( lss_null != ( path = gv_seq_path( a, arg, &seq ) ) )
		{
			lss_str p = g_strdup( path );

			gv_do_restore( a, p, seq );
			g_free( p );
			if( lss_null != g_last_undo )
				g_signal_emit_by_name( g_last_undo, "button-clicked" );
		}
	}
}
