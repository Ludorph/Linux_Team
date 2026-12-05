#include <adwaita.h>

#include "app.h"

/// 페이지 하나를 AdwStatusPage 로 만든다 (Task 3, 4 에서 실제 내용으로 바꾼다)
static GtkWidget* gv_status_page( lss_cstr icon, lss_cstr title, lss_cstr desc )
{
	GtkWidget* page = adw_status_page_new( );

	adw_status_page_set_icon_name( ADW_STATUS_PAGE( page ), icon );
	adw_status_page_set_title( ADW_STATUS_PAGE( page ), title );
	if( lss_null != desc )
		adw_status_page_set_description( ADW_STATUS_PAGE( page ), desc );
	return page;
}

void gv_app_toast( gv_app* a, lss_cstr text )
{
	do
	{
		if( lss_null != a && lss_null != a->toasts && lss_null != text )
			break;
		return;
	} while( lss_false );

	adw_toast_overlay_add_toast( a->toasts, adw_toast_new( text ) );
}

/// 창 골격: AdwApplicationWindow > AdwToolbarView( AdwHeaderBar ) > AdwToastOverlay > GtkStack
static void gv_build_window( gv_app* a )
{
	GtkWidget* win = adw_application_window_new( GTK_APPLICATION( a->app ) );
	GtkWidget* view = adw_toolbar_view_new( );
	GtkWidget* header = adw_header_bar_new( );
	GtkWidget* toasts = adw_toast_overlay_new( );
	GtkWidget* pages = gtk_stack_new( );

	gtk_window_set_title( GTK_WINDOW( win ), GV_APP_NAME );
	gtk_window_set_default_size( GTK_WINDOW( win ), 1100, 720 );
	gtk_widget_set_size_request( win, 640, 480 );

	gtk_stack_set_transition_type( GTK_STACK( pages ), GTK_STACK_TRANSITION_TYPE_CROSSFADE );
	gtk_stack_add_named( GTK_STACK( pages ),
		gv_status_page( "folder-symbolic", "버전을 기록할 폴더를 골라 주세요",
			"파일을 저장할 때마다 자동으로 기록돼요" ), GV_PAGE_START );
	gtk_stack_add_named( GTK_STACK( pages ), gtk_label_new( "타임라인" ), GV_PAGE_MAIN );
	gtk_stack_add_named( GTK_STACK( pages ),
		gv_status_page( "dialog-warning-symbolic", "저장소를 열지 못했어요", lss_null ), GV_PAGE_ERROR );
	gtk_stack_set_visible_child_name( GTK_STACK( pages ), GV_PAGE_START );

	adw_toast_overlay_set_child( ADW_TOAST_OVERLAY( toasts ), pages );
	adw_toolbar_view_add_top_bar( ADW_TOOLBAR_VIEW( view ), header );
	adw_toolbar_view_set_content( ADW_TOOLBAR_VIEW( view ), toasts );
	adw_application_window_set_content( ADW_APPLICATION_WINDOW( win ), view );

	a->win = GTK_WINDOW( win );
	a->header = ADW_HEADER_BAR( header );
	a->toasts = ADW_TOAST_OVERLAY( toasts );
	a->pages = GTK_STACK( pages );
}

static void gv_on_activate( GApplication* app, lss_ptr ud )
{
	gv_app* a = ud;

	( void )app;
	if( lss_null == a->win )
		gv_build_window( a );
	gtk_window_present( a->win );
}

lss_i32 main( lss_i32 argc, lss_str* argv )
{
	gv_app	a = { 0 };
	lss_i32	ret;

	/// style.css 는 AdwApplication 이 리소스 기본 경로(앱 id 에서 유도)에서 자동으로 로드한다
	a.app = adw_application_new( GV_APP_ID, G_APPLICATION_DEFAULT_FLAGS );
	g_signal_connect( a.app, "activate", G_CALLBACK( gv_on_activate ), &a );
	ret = g_application_run( G_APPLICATION( a.app ), argc, argv );
	g_object_unref( a.app );
	return ret;
}
