/// 창 골격: 헤더바(폴더 메뉴, 탭, 실시간 표시, 커밋하기), 배너, 요약 카드, 본문 배치, 오류 페이지, 토스트
#define G_LOG_DOMAIN "myvcs"

#include <adwaita.h>

#include "app.h"

#define GV_LIST_WIDTH		360		/// 왼쪽 목록 기본 폭
#define GV_LIST_MIN_WIDTH	280

/// ---- 오류 페이지 ----

static GtkWidget* gv_status_page( lss_cstr icon, lss_cstr title, lss_cstr desc )
{
	GtkWidget* page = adw_status_page_new( );

	adw_status_page_set_icon_name( ADW_STATUS_PAGE( page ), icon );
	adw_status_page_set_title( ADW_STATUS_PAGE( page ), title );
	if( lss_null != desc )
		adw_status_page_set_description( ADW_STATUS_PAGE( page ), desc );
	return page;
}

static void gv_on_retry( GtkButton* btn, lss_ptr ud )
{
	gv_app*	a = ud;
	lss_str	root;

	( void )btn;
	if( lss_null == a->root )
		return;
	root = g_strdup( a->root );							/// open 이 a->root 를 바꾸므로 복사해서 넘긴다
	gv_app_open_repo( a, root );
	g_free( root );
}

static void gv_on_other_folder( GtkButton* btn, lss_ptr ud )
{
	( void )btn;
	gv_start_pick_folder( ud );
}

static GtkWidget* gv_build_error_page( gv_app* a )
{
	GtkWidget* page = gv_status_page( "dialog-warning-symbolic", "저장소를 열지 못했어요", lss_null );
	GtkWidget* box = gtk_box_new( GTK_ORIENTATION_HORIZONTAL, 12 );
	GtkWidget* retry = gtk_button_new_with_label( "다시 시도" );
	GtkWidget* other = gtk_button_new_with_label( "다른 폴더 열기" );

	gtk_widget_set_halign( box, GTK_ALIGN_CENTER );
	gtk_widget_add_css_class( retry, "pill" );
	gtk_widget_add_css_class( retry, "suggested-action" );
	gtk_widget_add_css_class( other, "pill" );
	g_signal_connect( retry, "clicked", G_CALLBACK( gv_on_retry ), a );
	g_signal_connect( other, "clicked", G_CALLBACK( gv_on_other_folder ), a );
	gtk_box_append( GTK_BOX( box ), retry );
	gtk_box_append( GTK_BOX( box ), other );
	adw_status_page_set_child( ADW_STATUS_PAGE( page ), box );

	a->error_page = ADW_STATUS_PAGE( page );
	a->error_retry = retry;
	return page;
}

/// ---- 헤더 ----

static void gv_on_commit_clicked( GtkButton* btn, lss_ptr ud )
{
	( void )btn;
	gv_app_request_commit( ud );
}

/// 실시간 표시: 깜빡이는 점 + "실시간" (감시가 멈추면 회색 "일시 중지")
static GtkWidget* gv_build_live_pill( gv_app* a )
{
	GtkWidget* pill = gtk_box_new( GTK_ORIENTATION_HORIZONTAL, 6 );
	GtkWidget* dot = gtk_box_new( GTK_ORIENTATION_HORIZONTAL, 0 );
	GtkWidget* label = gtk_label_new( "실시간" );

	gtk_widget_add_css_class( pill, "live-pill" );		/// libadwaita 의 버튼 클래스 .pill 과 겹치지 않게
	gtk_widget_add_css_class( dot, "live-dot" );
	gtk_widget_set_valign( pill, GTK_ALIGN_CENTER );
	gtk_widget_set_valign( dot, GTK_ALIGN_CENTER );
	gtk_widget_set_tooltip_text( pill, "파일을 저장하면 바로 기록돼요" );
	gtk_box_append( GTK_BOX( pill ), dot );
	gtk_box_append( GTK_BOX( pill ), label );

	a->live_pill = pill;
	a->live_dot = dot;
	a->live_label = GTK_LABEL( label );
	return pill;
}

/// 헤더 가운데: 저장소가 열리면 탭(AdwViewSwitcher), 아니면 앱 이름
static GtkWidget* gv_build_title( gv_app* a, AdwViewStack* views )
{
	GtkWidget* stack = gtk_stack_new( );
	GtkWidget* title = adw_window_title_new( GV_APP_NAME, "" );
	GtkWidget* sw = adw_view_switcher_new( );

	adw_view_switcher_set_stack( ADW_VIEW_SWITCHER( sw ), views );
	adw_view_switcher_set_policy( ADW_VIEW_SWITCHER( sw ), ADW_VIEW_SWITCHER_POLICY_WIDE );
	gtk_stack_add_named( GTK_STACK( stack ), title, "title" );
	gtk_stack_add_named( GTK_STACK( stack ), sw, "tabs" );
	gtk_stack_set_transition_type( GTK_STACK( stack ), GTK_STACK_TRANSITION_TYPE_CROSSFADE );

	a->title = ADW_WINDOW_TITLE( title );
	a->title_stack = GTK_STACK( stack );
	return stack;
}

/// ---- 요약 카드 ----

static GtkWidget* gv_card( lss_cstr caption, GtkLabel** value_out )
{
	GtkWidget* card = gtk_box_new( GTK_ORIENTATION_VERTICAL, 2 );
	GtkWidget* value = gtk_label_new( "–" );
	GtkWidget* cap = gtk_label_new( caption );

	gtk_widget_add_css_class( card, "card" );
	gtk_widget_add_css_class( card, "summary-card" );
	gtk_widget_add_css_class( value, "summary-value" );
	gtk_widget_add_css_class( cap, "dim-label" );
	gtk_widget_add_css_class( cap, "caption" );
	gtk_label_set_xalign( GTK_LABEL( value ), 0 );
	gtk_label_set_xalign( GTK_LABEL( cap ), 0 );
	gtk_widget_set_hexpand( card, TRUE );
	gtk_box_append( GTK_BOX( card ), cap );
	gtk_box_append( GTK_BOX( card ), value );
	*value_out = GTK_LABEL( value );
	return card;
}

static GtkWidget* gv_build_cards( gv_app* a )
{
	GtkWidget* row = gtk_box_new( GTK_ORIENTATION_HORIZONTAL, 12 );

	gtk_box_set_homogeneous( GTK_BOX( row ), TRUE );
	gtk_widget_add_css_class( row, "summary-row" );
	gtk_box_append( GTK_BOX( row ), gv_card( "커밋", &a->card_commits ) );
	gtk_box_append( GTK_BOX( row ), gv_card( "미커밋 스냅샷", &a->card_pending ) );
	gtk_box_append( GTK_BOX( row ), gv_card( "감시 중인 파일", &a->card_tracked ) );
	gtk_box_append( GTK_BOX( row ), gv_card( "마지막 변경", &a->card_last ) );
	return row;
}

static void gv_update_last_change( gv_app* a )
{
	gv_summary	s;
	lss_str		text;

	if( lss_null == a->model || lss_null == a->card_last )
		return;
	s = gv_model_summary( a->model );
	if( 0 == s.last_change )
	{
		gtk_label_set_text( a->card_last, "없음" );
		return;
	}
	text = gv_format_relative( s.last_change, g_get_real_time( ) / G_USEC_PER_SEC );
	gtk_label_set_text( a->card_last, text );
	g_free( text );
}

static gboolean gv_on_clock( lss_ptr ud )
{
	gv_update_last_change( ud );
	return G_SOURCE_CONTINUE;
}

/// ---- 본문 ----

/// 화면 모듈이 들어갈 빈 자리. 모듈이 생기기 전에는 안내 문구를 둔다
static GtkBox* gv_slot( lss_cstr placeholder )
{
	GtkWidget* box = gtk_box_new( GTK_ORIENTATION_VERTICAL, 0 );
	GtkWidget* label = gtk_label_new( placeholder );

	gtk_widget_set_vexpand( box, TRUE );
	gtk_widget_set_hexpand( box, TRUE );
	gtk_widget_set_vexpand( label, TRUE );
	gtk_widget_add_css_class( label, "dim-label" );
	gtk_box_append( GTK_BOX( box ), label );
	return GTK_BOX( box );
}

/// 메인 페이지: 요약 카드 / [왼쪽 목록(탭) | 오른쪽 상세]
static GtkWidget* gv_build_main_page( gv_app* a, AdwViewStack* views )
{
	GtkWidget*			page = gtk_box_new( GTK_ORIENTATION_VERTICAL, 0 );
	GtkWidget*			paned = gtk_paned_new( GTK_ORIENTATION_HORIZONTAL );
	AdwViewStackPage*	p;

	a->timeline_slot = GTK_BOX( gtk_box_new( GTK_ORIENTATION_VERTICAL, 0 ) );
	a->commits_slot = GTK_BOX( gtk_box_new( GTK_ORIENTATION_VERTICAL, 0 ) );
	gtk_box_append( a->timeline_slot, gv_timeline_new( a, lss_false ) );
	gtk_box_append( a->commits_slot, gv_timeline_new( a, lss_true ) );
	a->changes_slot = gv_slot( "변경사항" );
	a->detail_slot = GTK_BOX( gtk_box_new( GTK_ORIENTATION_VERTICAL, 0 ) );
	gtk_box_append( a->detail_slot, gv_detail_new( a ) );

	p = adw_view_stack_add_titled_with_icon( views, GTK_WIDGET( a->timeline_slot ), "timeline", "타임라인",
		"document-open-recent-symbolic" );
	( void )p;
	adw_view_stack_add_titled_with_icon( views, GTK_WIDGET( a->commits_slot ), "commits", "커밋",
		"object-select-symbolic" );
	adw_view_stack_add_titled_with_icon( views, GTK_WIDGET( a->changes_slot ), "changes", "변경사항",
		"document-edit-symbolic" );
	gtk_widget_set_size_request( GTK_WIDGET( views ), GV_LIST_MIN_WIDTH, -1 );

	gtk_paned_set_start_child( GTK_PANED( paned ), GTK_WIDGET( views ) );
	gtk_paned_set_end_child( GTK_PANED( paned ), GTK_WIDGET( a->detail_slot ) );
	gtk_paned_set_resize_start_child( GTK_PANED( paned ), FALSE );
	gtk_paned_set_shrink_start_child( GTK_PANED( paned ), FALSE );
	gtk_paned_set_shrink_end_child( GTK_PANED( paned ), FALSE );
	gtk_paned_set_position( GTK_PANED( paned ), GV_LIST_WIDTH );
	gtk_widget_set_vexpand( paned, TRUE );
	gtk_widget_add_css_class( paned, "main-paned" );

	gtk_box_append( GTK_BOX( page ), gv_build_cards( a ) );
	gtk_box_append( GTK_BOX( page ), paned );
	return page;
}

/// ---- 배너 ----

static void gv_on_pending_banner( AdwBanner* banner, lss_ptr ud )
{
	( void )banner;
	gv_app_request_commit( ud );
}

static void gv_on_warn_banner( AdwBanner* banner, lss_ptr ud )
{
	( void )ud;
	adw_banner_set_revealed( banner, FALSE );			/// "닫기"
}

/// 모델이 다시 읽힐 때마다: 배너, 카드, 실시간 표시
static void gv_window_refresh( gv_app* a, lss_ptr ud )
{
	gv_summary	s;
	lss_str		text;

	( void )ud;
	if( lss_null == a->model )
		return;
	s = gv_model_summary( a->model );

	text = g_strdup_printf( "%u", s.commits );		gtk_label_set_text( a->card_commits, text ); g_free( text );
	text = g_strdup_printf( "%u", s.pending );		gtk_label_set_text( a->card_pending, text ); g_free( text );
	text = g_strdup_printf( "%u", s.tracked );		gtk_label_set_text( a->card_tracked, text ); g_free( text );
	gv_update_last_change( a );

	text = g_strdup_printf( "커밋하지 않은 스냅샷이 %u개 있어요", s.pending );
	adw_banner_set_title( a->pending_banner, text );
	adw_banner_set_revealed( a->pending_banner, 0 < s.pending );
	g_free( text );

	if( lss_null != a->watcher )
	{
		gtk_widget_remove_css_class( a->live_dot, "paused" );
		gtk_label_set_text( a->live_label, "실시간" );
	}
	else
	{
		gtk_widget_add_css_class( a->live_dot, "paused" );
		gtk_label_set_text( a->live_label, "일시 중지" );
	}
	g_debug( "window: commits=%u pending=%u tracked=%u banner=%s", s.commits, s.pending, s.tracked,
		0 < s.pending ? "shown" : "hidden" );
}

/// ---- 창 ----

/// AdwApplicationWindow > AdwToolbarView( 헤더, 배너 2개 ) > AdwToastOverlay > GtkStack( 시작 / 메인 / 오류 )
void gv_window_build( gv_app* a )
{
	GtkWidget*		win = adw_application_window_new( GTK_APPLICATION( a->app ) );
	GtkWidget*		view = adw_toolbar_view_new( );
	GtkWidget*		header = adw_header_bar_new( );
	GtkWidget*		toasts = adw_toast_overlay_new( );
	GtkWidget*		pages = gtk_stack_new( );
	GtkWidget*		commit = gtk_button_new_with_label( "커밋하기" );
	GtkWidget*		pending = adw_banner_new( "" );
	GtkWidget*		warn = adw_banner_new( "" );
	AdwViewStack*	views = ADW_VIEW_STACK( adw_view_stack_new( ) );

	gtk_window_set_title( GTK_WINDOW( win ), GV_APP_NAME );
	gtk_window_set_default_size( GTK_WINDOW( win ), 1100, 720 );
	gtk_widget_set_size_request( win, 640, 480 );

	/// 헤더: [폴더 ▾]  [타임라인|커밋|변경사항]  ● 실시간 [커밋하기]
	gtk_widget_add_css_class( commit, "suggested-action" );	/// 화면에서 강조 버튼은 이것 하나
	gtk_widget_set_tooltip_text( commit, "미커밋 스냅샷을 하나의 커밋으로 묶어요 (Ctrl+Enter)" );
	g_signal_connect( commit, "clicked", G_CALLBACK( gv_on_commit_clicked ), a );
	a->commit_btn = commit;
	adw_header_bar_pack_start( ADW_HEADER_BAR( header ), gv_folder_button_new( a ) );
	adw_header_bar_set_title_widget( ADW_HEADER_BAR( header ), gv_build_title( a, views ) );
	adw_header_bar_pack_end( ADW_HEADER_BAR( header ), commit );
	adw_header_bar_pack_end( ADW_HEADER_BAR( header ), gv_build_live_pill( a ) );

	/// 배너: 경고(닫기) / 미커밋(지금 커밋)
	adw_banner_set_button_label( ADW_BANNER( warn ), "닫기" );
	gtk_widget_add_css_class( warn, "warning-banner" );
	g_signal_connect( warn, "button-clicked", G_CALLBACK( gv_on_warn_banner ), a );
	adw_banner_set_button_label( ADW_BANNER( pending ), "지금 커밋" );
	g_signal_connect( pending, "button-clicked", G_CALLBACK( gv_on_pending_banner ), a );
	a->warn_banner = ADW_BANNER( warn );
	a->pending_banner = ADW_BANNER( pending );
	a->views = views;

	gtk_stack_set_transition_type( GTK_STACK( pages ), GTK_STACK_TRANSITION_TYPE_CROSSFADE );
	gtk_stack_add_named( GTK_STACK( pages ), gv_start_page_new( a ), GV_PAGE_START );
	gtk_stack_add_named( GTK_STACK( pages ), gv_build_main_page( a, views ), GV_PAGE_MAIN );
	gtk_stack_add_named( GTK_STACK( pages ), gv_build_error_page( a ), GV_PAGE_ERROR );

	adw_toast_overlay_set_child( ADW_TOAST_OVERLAY( toasts ), pages );
	adw_toolbar_view_add_top_bar( ADW_TOOLBAR_VIEW( view ), header );
	adw_toolbar_view_add_top_bar( ADW_TOOLBAR_VIEW( view ), warn );
	adw_toolbar_view_add_top_bar( ADW_TOOLBAR_VIEW( view ), pending );
	adw_toolbar_view_set_content( ADW_TOOLBAR_VIEW( view ), toasts );
	adw_application_window_set_content( ADW_APPLICATION_WINDOW( win ), view );

	a->win = GTK_WINDOW( win );
	a->header = ADW_HEADER_BAR( header );
	a->toasts = ADW_TOAST_OVERLAY( toasts );
	a->pages = GTK_STACK( pages );

	gv_app_add_refresh( a, gv_window_refresh, lss_null );
	a->clock_src = g_timeout_add_seconds( 30, gv_on_clock, a );
	gv_window_show_page( a, GV_PAGE_START );
}

void gv_window_show_page( gv_app* a, lss_cstr name )
{
	lss_bool main;

	if( lss_null == a || lss_null == a->pages )
		return;
	main = 0 == g_strcmp0( name, GV_PAGE_MAIN ) ? lss_true : lss_false;
	gtk_stack_set_visible_child_name( a->pages, name );
	g_debug( "page: %s", name );

	/// 저장소가 열린 화면에서만 탭, 실시간 표시, 커밋하기, 미커밋 배너를 보인다
	gtk_stack_set_visible_child_name( a->title_stack, lss_true == main ? "tabs" : "title" );
	gtk_widget_set_visible( a->live_pill, lss_true == main );
	gtk_widget_set_visible( a->commit_btn, lss_true == main );
	if( lss_false == main )
		adw_banner_set_revealed( a->pending_banner, FALSE );
	if( 0 == g_strcmp0( name, GV_PAGE_START ) )
		gv_start_refresh( a );							/// 최근 폴더 목록을 최신으로
}

void gv_window_show_error( gv_app* a, lss_cstr title, lss_cstr desc, lss_bool retry )
{
	if( lss_null == a || lss_null == a->error_page )
		return;
	adw_status_page_set_title( a->error_page, title );
	adw_status_page_set_description( a->error_page, desc );
	gtk_widget_set_visible( a->error_retry, lss_true == retry );
	g_debug( "error page: %s / %s", title, lss_null != desc ? desc : "" );
	gv_window_show_page( a, GV_PAGE_ERROR );
}

void gv_app_toast( gv_app* a, lss_cstr text )
{
	do
	{
		if( lss_null != a && lss_null != a->toasts && lss_null != text )
			break;
		return;
	} while( lss_false );

	g_debug( "toast: %s", text );
	adw_toast_overlay_add_toast( a->toasts, adw_toast_new( text ) );
}

void gv_app_warn( gv_app* a, lss_cstr text )
{
	do
	{
		if( lss_null != a && lss_null != a->warn_banner && lss_null != text )
			break;
		return;
	} while( lss_false );

	g_debug( "warn: %s", text );
	adw_banner_set_title( a->warn_banner, text );		/// 여러 개면 가장 최근 것
	adw_banner_set_revealed( a->warn_banner, TRUE );
}

void gv_app_request_commit( gv_app* a )
{
	if( lss_null == a || lss_null == a->model )
		return;
	if( 0 == gv_model_summary( a->model ).pending )
	{
		gv_app_toast( a, "커밋할 변경사항이 없어요" );
		return;
	}
	gv_app_toast( a, "커밋 창은 준비 중이에요" );		/// Task 8 에서 커밋 창으로 바꾼다
}

void gv_app_request_restore( gv_app* a, lss_cstr path, lss_u32 seq, lss_cstr version_label, lss_bool deletes )
{
	if( lss_null == a || lss_null == a->model || lss_null == path )
		return;
	g_debug( "restore requested: %s #%u (%s)%s", path, seq, version_label, lss_true == deletes ? " deletes" : "" );
	gv_app_toast( a, "복원 확인 창은 준비 중이에요" );	/// Task 8 에서 확인 창으로 바꾼다
}
