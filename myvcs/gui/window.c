/// 창 골격, 페이지 전환, 오류 페이지, 토스트
#define G_LOG_DOMAIN "myvcs"

#include <adwaita.h>

#include "app.h"

/// 페이지 하나를 AdwStatusPage 로 만든다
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

/// 창 골격: AdwApplicationWindow > AdwToolbarView( AdwHeaderBar ) > AdwToastOverlay > GtkStack
void gv_window_build( gv_app* a )
{
	GtkWidget* win = adw_application_window_new( GTK_APPLICATION( a->app ) );
	GtkWidget* view = adw_toolbar_view_new( );
	GtkWidget* header = adw_header_bar_new( );
	GtkWidget* title = adw_window_title_new( GV_APP_NAME, "" );
	GtkWidget* toasts = adw_toast_overlay_new( );
	GtkWidget* pages = gtk_stack_new( );
	GtkWidget* placeholder = gtk_label_new( "" );

	gtk_window_set_title( GTK_WINDOW( win ), GV_APP_NAME );
	gtk_window_set_default_size( GTK_WINDOW( win ), 1100, 720 );
	gtk_widget_set_size_request( win, 640, 480 );
	adw_header_bar_set_title_widget( ADW_HEADER_BAR( header ), title );

	gtk_stack_set_transition_type( GTK_STACK( pages ), GTK_STACK_TRANSITION_TYPE_CROSSFADE );
	adw_header_bar_pack_start( ADW_HEADER_BAR( header ), gv_folder_button_new( a ) );

	gtk_stack_add_named( GTK_STACK( pages ), gv_start_page_new( a ), GV_PAGE_START );
	gtk_stack_add_named( GTK_STACK( pages ), placeholder, GV_PAGE_MAIN );
	gtk_stack_add_named( GTK_STACK( pages ), gv_build_error_page( a ), GV_PAGE_ERROR );
	gtk_stack_set_visible_child_name( GTK_STACK( pages ), GV_PAGE_START );

	adw_toast_overlay_set_child( ADW_TOAST_OVERLAY( toasts ), pages );
	adw_toolbar_view_add_top_bar( ADW_TOOLBAR_VIEW( view ), header );
	adw_toolbar_view_set_content( ADW_TOOLBAR_VIEW( view ), toasts );
	adw_application_window_set_content( ADW_APPLICATION_WINDOW( win ), view );

	a->win = GTK_WINDOW( win );
	a->header = ADW_HEADER_BAR( header );
	a->title = ADW_WINDOW_TITLE( title );
	a->toasts = ADW_TOAST_OVERLAY( toasts );
	a->pages = GTK_STACK( pages );
	a->main_placeholder = GTK_LABEL( placeholder );
}

void gv_window_show_page( gv_app* a, lss_cstr name )
{
	if( lss_null == a || lss_null == a->pages )
		return;
	gtk_stack_set_visible_child_name( a->pages, name );
	g_debug( "page: %s", name );
	/// 저장소가 열려 있지 않은 페이지에서는 헤더 부제(폴더 경로)를 비운다
	if( 0 != g_strcmp0( name, GV_PAGE_MAIN ) )
		adw_window_title_set_subtitle( a->title, "" );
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
	AdwToast* toast;

	do
	{
		if( lss_null != a && lss_null != a->toasts && lss_null != text )
			break;
		return;
	} while( lss_false );

	g_debug( "warn: %s", text );
	toast = adw_toast_new( text );
	adw_toast_set_timeout( toast, 0 );					/// 경고는 사용자가 닫을 때까지 남긴다
	adw_toast_overlay_add_toast( a->toasts, toast );
}
