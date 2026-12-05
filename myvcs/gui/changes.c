/// 변경사항 탭: 마지막 커밋 이후 바뀐 파일 목록 (같은 파일의 여러 스냅샷은 한 줄로)
#define G_LOG_DOMAIN "myvcs"

#include <string.h>

#include <adwaita.h>

#include "app.h"

#define GV_TAB_NAME		"changes"

typedef struct gv_changes
{
	gv_app*			a;
	GtkStack*		stack;			/// "list" ↔ "empty"
	GtkListBox*		list;
	GtkScrolledWindow*	scroll;
	mv_change*		items;			/// 다음 갱신까지 유지 (행 인덱스로 가리킨다)
	lss_u32			count;
	lss_str			selected;		/// 고른 파일 경로, 없으면 lss_null
	lss_bool		rebuilding;
} gv_changes;

static lss_bool gv_tab_visible( gv_changes* c )
{
	return 0 == g_strcmp0( adw_view_stack_get_visible_child_name( c->a->views ), GV_TAB_NAME ) ? lss_true : lss_false;
}

static const mv_change* gv_change_of( gv_changes* c, GtkListBoxRow* row )
{
	lss_i32 i;

	if( lss_null == row )
		return lss_null;
	i = gtk_list_box_row_get_index( row );
	return ( 0 <= i && (lss_u32)i < c->count ) ? &c->items[ i ] : lss_null;
}

/// 상세 패널에 보낸다. 이 탭이 보일 때만 (상세 패널은 세 탭이 같이 쓴다)
static void gv_emit( gv_changes* c, GtkListBoxRow* row )
{
	const mv_change* ch = gv_change_of( c, row );

	if( lss_false == gv_tab_visible( c ) )
		return;
	g_debug( "select(changes): %s", lss_null != ch ? ch->path : "(none)" );
	gv_detail_show_change( c->a, ch );
}

/// ---- 행 ----

static GtkWidget* gv_change_row( const mv_change* ch )
{
	GtkWidget*	row = gtk_list_box_row_new( );
	GtkWidget*	box = gtk_box_new( GTK_ORIENTATION_HORIZONTAL, 10 );
	GtkWidget*	badge = gtk_label_new( gv_status_label( ch->status ) );
	GtkWidget*	path;
	GtkWidget*	count;
	lss_str		cls = g_strdup_printf( "st-%c", g_ascii_tolower( (lss_i8)ch->status ) );
	lss_str		text;

	if( MV_CH_RENAMED == ch->status && lss_null != ch->old_path )
		text = g_strdup_printf( "%s → %s", ch->old_path, ch->path );
	else
		text = g_strdup( ch->path );
	path = gtk_label_new( text );
	gtk_label_set_xalign( GTK_LABEL( path ), 0 );
	gtk_label_set_ellipsize( GTK_LABEL( path ), PANGO_ELLIPSIZE_MIDDLE );
	gtk_widget_set_hexpand( path, TRUE );
	gtk_widget_set_tooltip_text( path, text );
	g_free( text );

	text = g_strdup_printf( "스냅샷 %u개", ch->snapshot_count );
	count = gtk_label_new( text );
	gtk_widget_add_css_class( count, "dim-label" );
	gtk_widget_add_css_class( count, "caption" );
	g_free( text );

	gtk_widget_add_css_class( badge, "st-badge" );
	gtk_widget_add_css_class( badge, "ch-badge" );
	gtk_widget_add_css_class( badge, cls );
	gtk_widget_set_valign( badge, GTK_ALIGN_CENTER );
	gtk_box_append( GTK_BOX( box ), badge );
	gtk_box_append( GTK_BOX( box ), path );
	gtk_box_append( GTK_BOX( box ), count );
	gtk_widget_add_css_class( box, "ch-row" );
	gtk_list_box_row_set_child( GTK_LIST_BOX_ROW( row ), box );
	g_free( cls );
	return row;
}

static void gv_on_row_selected( GtkListBox* list, GtkListBoxRow* row, lss_ptr ud )
{
	gv_changes*			c = ud;
	const mv_change*	ch = gv_change_of( c, row );

	( void )list;
	if( lss_true == c->rebuilding )
		return;
	g_free( c->selected );
	c->selected = lss_null != ch ? g_strdup( ch->path ) : lss_null;
	gv_emit( c, row );
}

static void gv_on_tab_changed( GObject* stack, GParamSpec* pspec, lss_ptr ud )
{
	gv_changes* c = ud;

	( void )stack;
	( void )pspec;
	gv_emit( c, gtk_list_box_get_selected_row( c->list ) );		/// 보이게 된 경우만 실제로 보낸다
}

/// ---- 다시 그리기 ----

static void gv_changes_refresh( gv_app* a, lss_ptr ud )
{
	gv_changes*			c = ud;
	AdwViewStackPage*	page;
	GtkAdjustment*		adj = gtk_scrolled_window_get_vadjustment( c->scroll );
	gdouble				scroll = gtk_adjustment_get_value( adj );
	GtkListBoxRow*		keep = lss_null;
	lss_u32				i;

	if( lss_null == a->model )
		return;
	log_changes_free( c->items, c->count );
	c->items = lss_null;
	c->count = 0;
	if( -1 == gv_model_pending( a->model, &c->items, &c->count ) )
	{
		c->items = lss_null;
		c->count = 0;
	}

	c->rebuilding = lss_true;
	gtk_list_box_remove_all( c->list );
	for( i = 0; i < c->count; i++ )
	{
		GtkWidget* row = gv_change_row( &c->items[ i ] );

		gtk_list_box_append( c->list, row );
		if( lss_null != c->selected && 0 == strcmp( c->selected, c->items[ i ].path ) )
			keep = GTK_LIST_BOX_ROW( row );
	}
	if( lss_null != keep )
		gtk_list_box_select_row( c->list, keep );
	else
		g_clear_pointer( &c->selected, g_free );			/// 고른 파일이 목록에서 사라졌다 (커밋했거나 원래대로 돌아옴)
	c->rebuilding = lss_false;

	gtk_stack_set_visible_child_name( c->stack, 0 < c->count ? "list" : "empty" );
	page = adw_view_stack_get_page( a->views, GTK_WIDGET( a->changes_slot ) );
	if( lss_null != page )
		adw_view_stack_page_set_badge_number( page, c->count );	/// 0 이면 배지가 숨는다
	gtk_adjustment_set_value( adj, scroll );
	gv_emit( c, keep );											/// 디스크가 바뀌었을 수 있으니 diff 도 다시
	g_debug( "changes: %u files", c->count );
}

static void gv_changes_free( lss_ptr p )
{
	gv_changes* c = p;

	g_signal_handlers_disconnect_by_data( c->a->views, c );
	log_changes_free( c->items, c->count );
	g_free( c->selected );
	g_free( c );
}

GtkWidget* gv_changes_new( gv_app* a )
{
	gv_changes*	c = g_new0( gv_changes, 1 );
	GtkWidget*	stack = gtk_stack_new( );
	GtkWidget*	scroll = gtk_scrolled_window_new( );
	GtkWidget*	list = gtk_list_box_new( );
	GtkWidget*	empty = adw_status_page_new( );
	lss_cstr	pick = g_getenv( "MYVCS_SCREENSHOT_SELECT" );

	c->a = a;
	c->stack = GTK_STACK( stack );
	c->list = GTK_LIST_BOX( list );
	c->scroll = GTK_SCROLLED_WINDOW( scroll );
	/// 개발용: MYVCS_SCREENSHOT_SELECT=w:<경로> 이면 처음부터 그 파일을 고른다
	if( lss_null != pick && 0 == strncmp( pick, "w:", 2 ) )
		c->selected = g_strdup( pick + 2 );

	gtk_list_box_set_selection_mode( c->list, GTK_SELECTION_SINGLE );
	gtk_widget_add_css_class( list, "navigation-sidebar" );
	g_signal_connect( list, "row-selected", G_CALLBACK( gv_on_row_selected ), c );
	g_signal_connect( a->views, "notify::visible-child-name", G_CALLBACK( gv_on_tab_changed ), c );
	gtk_scrolled_window_set_policy( c->scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC );
	gtk_scrolled_window_set_child( c->scroll, list );
	gtk_widget_set_vexpand( scroll, TRUE );

	adw_status_page_set_icon_name( ADW_STATUS_PAGE( empty ), "emblem-ok-symbolic" );
	adw_status_page_set_title( ADW_STATUS_PAGE( empty ), "변경사항이 모두 커밋됐어요" );
	adw_status_page_set_description( ADW_STATUS_PAGE( empty ), "파일을 고치면 여기에 모여요" );
	gtk_widget_add_css_class( empty, "compact" );

	gtk_stack_add_named( c->stack, scroll, "list" );
	gtk_stack_add_named( c->stack, empty, "empty" );
	gtk_stack_set_visible_child_name( c->stack, "empty" );
	gtk_widget_set_vexpand( stack, TRUE );

	g_object_set_data_full( G_OBJECT( stack ), "gv-changes", c, gv_changes_free );
	gv_app_add_refresh( a, gv_changes_refresh, c );
	return stack;
}
