/// 타임라인 / 커밋 목록: 세로 줄과 점, 날짜 구분 헤더, 커밋 아래 스냅샷 접기, 선택 유지
#define G_LOG_DOMAIN "myvcs"

#include <string.h>

#include <adwaita.h>

#include "app.h"

typedef struct gv_timeline
{
	gv_app*			a;
	lss_bool		commits_only;
	GtkWidget*		root;			/// 바깥 상자 (목록 + 빈 상태 안내)
	GtkListBox*		list;
	GtkScrolledWindow*	scroll;
	GtkWidget*		hint;			/// "파일을 저장하면 여기에 기록돼요"
	GHashTable*		expanded;		/// 펼친 부모 행의 키 ("c3", "o")
	lss_str			selected;		/// 선택한 행의 키 ("c3", "s12", "o"), 없으면 lss_null
	lss_bool		rebuilding;		/// 다시 만드는 중에는 선택 신호를 무시한다
} gv_timeline;

/// ---- 행 키 ----

/// 새로 읽어도 같은 행을 가리키는 이름. seq·커밋 id 는 log 에서 바뀌지 않는다
static lss_str gv_row_key( const gv_row* r )
{
	switch( r->kind )
	{
	case GV_ROW_COMMIT:		return g_strdup_printf( "c%u", r->commit->id );
	case GV_ROW_SNAPSHOT:	return g_strdup_printf( "s%u", r->snap->seq );
	case GV_ROW_OFFLINE:	return g_strdup( "o" );
	}
	return g_strdup( "?" );
}

static lss_i32 gv_row_index( GtkListBoxRow* row )
{
	return GPOINTER_TO_INT( g_object_get_data( G_OBJECT( row ), "gv-index" ) ) - 1;
}

static const gv_row* gv_row_of( gv_timeline* t, GtkListBoxRow* row )
{
	lss_u32			n;
	const gv_row*	rows;
	lss_i32			i;

	if( lss_null == row || lss_null == t->a->model )
		return lss_null;
	rows = gv_model_rows( t->a->model, &n );
	i = gv_row_index( row );
	return ( 0 <= i && (lss_u32)i < n ) ? &rows[ i ] : lss_null;
}

/// ---- 행 위젯 ----

static lss_i64 gv_now( void )
{
	return g_get_real_time( ) / G_USEC_PER_SEC;
}

/// 왼쪽 세로 줄과 점 (cairo). 행 높이 전체에 줄을 그려 행과 행 사이가 끊기지 않는다.
/// 색은 CSS 에서 받는다: 점 = 이 위젯의 color(.tl-rail.commit 등), 줄 = 부모 상자의 color(.tl-rail-box)
#define GV_RAIL_TOP		1
#define GV_RAIL_BOTTOM	2
#define GV_RAIL_CHILD	4		/// 자식 행: 점은 오른쪽으로 들여 쓰고 왼쪽에 본줄 자리를 둔다
#define GV_RAIL_TRUNK	8		/// 자식 행에서 본줄을 행 높이 전체로 이어 그린다
#define GV_RAIL_W		22		/// 본줄 칸 폭 (자식 행은 이 두 배)

static void gv_draw_rail( GtkDrawingArea* area, cairo_t* cr, int w, int h, lss_ptr ud )
{
	lss_i32		ends = GPOINTER_TO_INT( ud );
	GtkWidget*	self = GTK_WIDGET( area );
	lss_bool	filled = gtk_widget_has_css_class( self, "commit" ) ? lss_true : lss_false;
	gdouble		r = lss_true == filled ? 6.0 : 4.5;			/// 커밋은 큰 채운 점, 나머지는 작은 빈 원
	gdouble		x = 0 != ( ends & GV_RAIL_CHILD ) ? GV_RAIL_W * 1.5 : w / 2.0;
	gdouble		y = h / 2.0;
	GdkRGBA		dot;
	GdkRGBA		line;

	gtk_widget_get_color( self, &dot );
	gtk_widget_get_color( gtk_widget_get_parent( self ), &line );

	/// 세로 줄: 점 위·아래 (첫 행은 위, 마지막 행은 아래를 비운다)
	gdk_cairo_set_source_rgba( cr, &line );
	cairo_set_line_width( cr, 2.0 );
	if( 0 != ( ends & GV_RAIL_TRUNK ) )
	{
		cairo_move_to( cr, GV_RAIL_W / 2.0, 0 );
		cairo_line_to( cr, GV_RAIL_W / 2.0, h );
	}
	if( 0 != ( ends & GV_RAIL_TOP ) )
	{
		cairo_move_to( cr, x, 0 );
		cairo_line_to( cr, x, y - r - 2.0 );
	}
	if( 0 != ( ends & GV_RAIL_BOTTOM ) )
	{
		cairo_move_to( cr, x, y + r + 2.0 );
		cairo_line_to( cr, x, h );
	}
	cairo_stroke( cr );

	gdk_cairo_set_source_rgba( cr, &dot );
	cairo_arc( cr, x, y, r, 0, 2 * G_PI );
	if( lss_true == filled )
		cairo_fill( cr );
	else
	{
		cairo_set_line_width( cr, 2.0 );
		cairo_stroke( cr );
	}
}

static GtkWidget* gv_rail( lss_cstr dot_class, lss_bool top, lss_bool bottom )
{
	GtkWidget*	box = gtk_box_new( GTK_ORIENTATION_VERTICAL, 0 );
	GtkWidget*	area = gtk_drawing_area_new( );
	lss_i32		ends = ( lss_true == top ? GV_RAIL_TOP : 0 ) | ( lss_true == bottom ? GV_RAIL_BOTTOM : 0 );

	gtk_widget_add_css_class( box, "tl-rail-box" );
	gtk_widget_add_css_class( area, "tl-rail" );
	gtk_widget_add_css_class( area, dot_class );
	gtk_drawing_area_set_content_width( GTK_DRAWING_AREA( area ), GV_RAIL_W );
	gtk_widget_set_vexpand( area, TRUE );
	gtk_drawing_area_set_draw_func( GTK_DRAWING_AREA( area ), gv_draw_rail, GINT_TO_POINTER( ends ), lss_null );
	gtk_box_append( GTK_BOX( box ), area );
	return box;
}

/// 자식 행: [본줄 칸][들여 쓴 점 칸]
static GtkWidget* gv_rail_child( lss_cstr dot_class, lss_bool top, lss_bool bottom, lss_bool trunk )
{
	GtkWidget*	box = gv_rail( dot_class, top, bottom );
	GtkWidget*	area = gtk_widget_get_first_child( box );
	lss_i32		ends = GV_RAIL_CHILD | ( lss_true == top ? GV_RAIL_TOP : 0 ) | ( lss_true == bottom ? GV_RAIL_BOTTOM : 0 )
					| ( lss_true == trunk ? GV_RAIL_TRUNK : 0 );

	gtk_drawing_area_set_content_width( GTK_DRAWING_AREA( area ), GV_RAIL_W * 2 );
	gtk_drawing_area_set_draw_func( GTK_DRAWING_AREA( area ), gv_draw_rail, GINT_TO_POINTER( ends ), lss_null );
	return box;
}

/// 행 제목과 부제
static void gv_row_texts( const gv_row* r, lss_i64 now, lss_str* title, lss_str* subtitle )
{
	lss_str when = gv_format_relative( r->time, now );

	switch( r->kind )
	{
	case GV_ROW_COMMIT:
		*title = g_strdup( r->commit->message );
		*subtitle = g_strdup_printf( "c%u · 파일 %u개 · %s", r->commit->id, r->count, when );
		break;
	case GV_ROW_OFFLINE:
		*title = g_strdup_printf( "앱이 꺼져 있는 동안 바뀐 파일 %u개", r->count );
		*subtitle = g_strdup_printf( "다시 열 때 찾았어요 · %s", when );
		break;
	case GV_ROW_SNAPSHOT:
	default:
		*title = g_strdup( gv_event_label( r->snap->event ) );
		if( MV_EV_RENAME == r->snap->event && lss_null != r->snap->old_path )
			*subtitle = g_strdup_printf( "%s → %s · %s", r->snap->old_path, r->snap->path, when );
		else if( MV_EV_RESTORE == r->snap->event )
			*subtitle = g_strdup_printf( "%s · #%u 버전으로 · %s", r->snap->path, r->snap->restore_from, when );
		else
			*subtitle = g_strdup_printf( "%s · %s", r->snap->path, when );
		break;
	}
	g_free( when );
}

static void gv_on_expand_toggled( GtkToggleButton* btn, lss_ptr ud );

/// first/last: 목록의 첫 행이면 위쪽 줄, 마지막 행이면 아래쪽 줄을 비운다
static GtkWidget* gv_make_row( gv_timeline* t, const gv_row* rows, lss_u32 n, lss_u32 i, lss_i64 now,
	lss_bool first, lss_bool last )
{
	const gv_row*	r = &rows[ i ];
	GtkWidget*		row = gtk_list_box_row_new( );
	GtkWidget*		box = gtk_box_new( GTK_ORIENTATION_HORIZONTAL, 10 );
	GtkWidget*		texts = gtk_box_new( GTK_ORIENTATION_VERTICAL, 2 );
	GtkWidget*		title_l;
	GtkWidget*		sub_l;
	lss_str			title;
	lss_str			subtitle;
	lss_str			key = gv_row_key( r );
	lss_cstr		dot;
	lss_bool		child = -1 != r->parent ? lss_true : lss_false;
	lss_u32			kids = 0;
	lss_u32			j;

	switch( r->kind )
	{
	case GV_ROW_COMMIT:		dot = "commit";		break;
	case GV_ROW_OFFLINE:	dot = "offline";	break;
	default:				dot = "snapshot";	break;
	}
	if( lss_true == child )
	{
		/// 자식 행: 위아래가 같은 부모의 자식이면 그쪽으로 잇고, 부모가 마지막 행이 아니면 본줄도 이어 그린다
		lss_bool up = 0 < i && r->parent == rows[ i - 1 ].parent ? lss_true : lss_false;
		lss_bool down = i + 1 < n && r->parent == rows[ i + 1 ].parent ? lss_true : lss_false;
		lss_bool trunk = lss_true;
		lss_u32 k;

		for( k = i + 1; k < n && -1 != rows[ k ].parent; k++ )
			;
		if( k >= n || ( lss_true == t->commits_only ) )
			trunk = lss_false;							/// 아래에 최상위 행이 더 없다
		gtk_box_append( GTK_BOX( box ), gv_rail_child( dot, up, down, trunk ) );
	}
	else
		gtk_box_append( GTK_BOX( box ), gv_rail( dot, lss_false == first, lss_false == last ) );

	gv_row_texts( r, now, &title, &subtitle );
	title_l = gtk_label_new( title );
	sub_l = gtk_label_new( subtitle );
	gtk_label_set_xalign( GTK_LABEL( title_l ), 0 );
	gtk_label_set_xalign( GTK_LABEL( sub_l ), 0 );
	gtk_label_set_ellipsize( GTK_LABEL( title_l ), PANGO_ELLIPSIZE_END );
	gtk_label_set_ellipsize( GTK_LABEL( sub_l ), PANGO_ELLIPSIZE_MIDDLE );	/// 긴 경로는 가운데를 줄인다
	gtk_widget_add_css_class( title_l, "tl-title" );
	gtk_widget_add_css_class( title_l, dot );
	gtk_widget_add_css_class( sub_l, "tl-sub" );
	gtk_widget_set_tooltip_text( row, subtitle );
	gtk_box_append( GTK_BOX( texts ), title_l );
	gtk_box_append( GTK_BOX( texts ), sub_l );
	gtk_widget_set_hexpand( texts, TRUE );
	gtk_widget_set_valign( texts, GTK_ALIGN_CENTER );
	gtk_box_append( GTK_BOX( box ), texts );

	/// 펼칠 자식이 있는 부모 행(커밋, 꺼진 동안 묶음)에는 펼침 버튼
	if( lss_false == t->commits_only && GV_ROW_SNAPSHOT != r->kind )
		for( j = i + 1; j < n && (lss_i32)i == rows[ j ].parent; j++ )
			kids++;
	if( 0 < kids )
	{
		GtkWidget*	btn = gtk_toggle_button_new( );
		lss_bool	open = g_hash_table_contains( t->expanded, key ) ? lss_true : lss_false;
		lss_str		tip = g_strdup_printf( "스냅샷 %u개 %s", kids, lss_true == open ? "접기" : "펼치기" );

		gtk_button_set_icon_name( GTK_BUTTON( btn ), lss_true == open ? "pan-down-symbolic" : "pan-end-symbolic" );
		gtk_toggle_button_set_active( GTK_TOGGLE_BUTTON( btn ), lss_true == open );
		gtk_widget_add_css_class( btn, "flat" );
		gtk_widget_add_css_class( btn, "circular" );
		gtk_widget_set_valign( btn, GTK_ALIGN_CENTER );
		gtk_widget_set_tooltip_text( btn, tip );
		g_object_set_data_full( G_OBJECT( btn ), "gv-key", g_strdup( key ), g_free );
		g_signal_connect( btn, "toggled", G_CALLBACK( gv_on_expand_toggled ), t );
		gtk_box_append( GTK_BOX( box ), btn );
		g_free( tip );
	}

	gtk_widget_add_css_class( box, "tl-row" );
	if( lss_true == child )
		gtk_widget_add_css_class( box, "tl-child" );
	gtk_list_box_row_set_child( GTK_LIST_BOX_ROW( row ), box );
	g_object_set_data( G_OBJECT( row ), "gv-index", GINT_TO_POINTER( (lss_i32)i + 1 ) );
	g_object_set_data_full( G_OBJECT( row ), "gv-key", key, g_free );
	if( lss_true == child )
		g_object_set_data_full( G_OBJECT( row ), "gv-parent", gv_row_key( &rows[ r->parent ] ), g_free );

	g_free( title );
	g_free( subtitle );
	return row;
}

/// ---- 필터, 헤더 ----

static gboolean gv_filter( GtkListBoxRow* row, lss_ptr ud )
{
	gv_timeline*	t = ud;
	lss_cstr		parent = g_object_get_data( G_OBJECT( row ), "gv-parent" );

	if( lss_null == parent )
		return TRUE;
	return g_hash_table_contains( t->expanded, parent );	/// 접힌 부모의 자식은 숨긴다
}

/// 날짜가 바뀌는 곳에 "오늘", "어제", "11월 24일 (월)" 헤더
static void gv_header( GtkListBoxRow* row, GtkListBoxRow* before, lss_ptr ud )
{
	gv_timeline*	t = ud;
	const gv_row*	r = gv_row_of( t, row );
	const gv_row*	b = gv_row_of( t, before );
	lss_i64			now = gv_now( );
	lss_str			day;
	lss_str			prev;
	GtkWidget*		label;

	/// 자식 행에는 헤더를 달지 않는다 (펼친 묶음이 날짜 헤더로 끊기지 않게)
	if( lss_null == r || -1 != r->parent )
	{
		gtk_list_box_row_set_header( row, lss_null );
		return;
	}
	/// 바로 위가 자식 행이면 그 위의 최상위 행과 날짜를 비교한다
	if( lss_null != before )
	{
		lss_i32 k = gtk_list_box_row_get_index( row ) - 1;

		for( ; 0 <= k; k-- )
		{
			b = gv_row_of( t, gtk_list_box_get_row_at_index( t->list, k ) );
			if( lss_null != b && -1 == b->parent )
				break;
		}
		if( 0 > k )
			b = lss_null;
	}
	day = gv_format_day( r->time, now );
	prev = lss_null != b ? gv_format_day( b->time, now ) : lss_null;
	if( lss_null != prev && 0 == strcmp( day, prev ) )
		gtk_list_box_row_set_header( row, lss_null );
	else
	{
		label = gtk_label_new( day );
		gtk_label_set_xalign( GTK_LABEL( label ), 0 );
		gtk_widget_add_css_class( label, "tl-header" );
		gtk_list_box_row_set_header( row, label );
	}
	g_free( day );
	g_free( prev );
}

/// ---- 선택 ----

static void gv_emit_select( gv_timeline* t, GtkListBoxRow* row )
{
	const gv_row* r = gv_row_of( t, row );

	g_debug( "select(%s): %s", lss_true == t->commits_only ? "commits" : "timeline",
		lss_null != row ? (lss_cstr)g_object_get_data( G_OBJECT( row ), "gv-key" ) : "(none)" );
	if( lss_null != t->a->on_select )
		t->a->on_select( t->a, r );
}

static void gv_on_row_selected( GtkListBox* list, GtkListBoxRow* row, lss_ptr ud )
{
	gv_timeline* t = ud;

	( void )list;
	if( lss_true == t->rebuilding )
		return;
	g_free( t->selected );
	t->selected = lss_null != row ? g_strdup( g_object_get_data( G_OBJECT( row ), "gv-key" ) ) : lss_null;
	gv_emit_select( t, row );
}

/// 탭을 바꾸면 그 탭에서 고른 행을 상세 패널에 다시 보인다
static void gv_on_tab_changed( GObject* stack, GParamSpec* pspec, lss_ptr ud )
{
	gv_timeline*	t = ud;
	lss_cstr		name = adw_view_stack_get_visible_child_name( ADW_VIEW_STACK( stack ) );

	( void )pspec;
	if( 0 == g_strcmp0( name, lss_true == t->commits_only ? "commits" : "timeline" ) )
		gv_emit_select( t, gtk_list_box_get_selected_row( t->list ) );
}

static void gv_on_expand_toggled( GtkToggleButton* btn, lss_ptr ud )
{
	gv_timeline*	t = ud;
	lss_cstr		key = g_object_get_data( G_OBJECT( btn ), "gv-key" );
	lss_bool		open = gtk_toggle_button_get_active( btn ) ? lss_true : lss_false;

	if( lss_true == open )
		g_hash_table_add( t->expanded, g_strdup( key ) );
	else
		g_hash_table_remove( t->expanded, key );
	gtk_button_set_icon_name( GTK_BUTTON( btn ), lss_true == open ? "pan-down-symbolic" : "pan-end-symbolic" );
	gtk_list_box_invalidate_filter( t->list );
	gtk_list_box_invalidate_headers( t->list );
	g_debug( "%s %s", lss_true == open ? "expand" : "collapse", key );
}

/// ---- 다시 그리기 ----

static void gv_timeline_refresh( gv_app* a, lss_ptr ud )
{
	gv_timeline*	t = ud;
	const gv_row*	rows;
	lss_u32			n;
	lss_u32			i;
	lss_u32			shown = 0;
	lss_u32			snaps = 0;
	lss_i64			now = gv_now( );
	GtkAdjustment*	adj = gtk_scrolled_window_get_vadjustment( t->scroll );
	gdouble			scroll = gtk_adjustment_get_value( adj );
	GtkListBoxRow*	keep = lss_null;

	lss_i32			first = -1;		/// 이 목록에 들어갈 첫 행과 마지막 행 (세로 줄 끝 처리)
	lss_i32			last = -1;

	if( lss_null == a->model )
		return;
	rows = gv_model_rows( a->model, &n );
	for( i = 0; i < n; i++ )
	{
		if( lss_true == t->commits_only && GV_ROW_COMMIT != rows[ i ].kind )
			continue;
		if( -1 == first )
			first = (lss_i32)i;
		last = (lss_i32)i;
	}

	/// 개발용: MYVCS_SCREENSHOT_EXPAND=1 이면 모든 부모 행을 펼친다 (스크린샷 확인용)
	if( lss_null != g_getenv( "MYVCS_SCREENSHOT_EXPAND" ) )
		for( i = 0; i < n; i++ )
			if( GV_ROW_SNAPSHOT != rows[ i ].kind )
				g_hash_table_add( t->expanded, gv_row_key( &rows[ i ] ) );

	t->rebuilding = lss_true;
	gtk_list_box_remove_all( t->list );
	for( i = 0; i < n; i++ )
	{
		GtkWidget* row;

		if( lss_true == t->commits_only && GV_ROW_COMMIT != rows[ i ].kind )
			continue;
		if( GV_ROW_SNAPSHOT == rows[ i ].kind )
			snaps++;
		row = gv_make_row( t, rows, n, i, now, (lss_i32)i == first, (lss_i32)i == last );
		gtk_list_box_append( t->list, row );
		if( lss_null != t->selected && 0 == g_strcmp0( t->selected, g_object_get_data( G_OBJECT( row ), "gv-key" ) ) )
			keep = GTK_LIST_BOX_ROW( row );
		if( lss_null == g_object_get_data( G_OBJECT( row ), "gv-parent" ) )
			shown++;
	}
	if( lss_null != keep )
		gtk_list_box_select_row( t->list, keep );
	else
	{
		g_clear_pointer( &t->selected, g_free );		/// 고른 행이 사라졌다
		gtk_list_box_unselect_all( t->list );
	}
	t->rebuilding = lss_false;

	/// 행 포인터가 새 log 를 가리키므로 상세 패널도 다시 그린다 (이 탭이 보이는 중일 때만)
	if( 0 == g_strcmp0( adw_view_stack_get_visible_child_name( a->views ),
			lss_true == t->commits_only ? "commits" : "timeline" ) )
		gv_emit_select( t, keep );

	gtk_widget_set_visible( t->hint, lss_false == t->commits_only && 0 == snaps );
	gtk_adjustment_set_value( adj, scroll );			/// 새로 그려도 스크롤 위치를 지킨다
	g_debug( "%s: %u rows, %u top-level", lss_true == t->commits_only ? "commits" : "timeline", n, shown );
}

static void gv_timeline_free( lss_ptr data )
{
	gv_timeline* t = data;

	g_hash_table_destroy( t->expanded );
	g_free( t->selected );
	g_free( t );
}

GtkWidget* gv_timeline_new( gv_app* a, lss_bool commits_only )
{
	gv_timeline*	t = g_new0( gv_timeline, 1 );
	GtkWidget*		root = gtk_box_new( GTK_ORIENTATION_VERTICAL, 0 );
	GtkWidget*		scroll = gtk_scrolled_window_new( );
	GtkWidget*		list = gtk_list_box_new( );
	GtkWidget*		hint = gtk_label_new( "파일을 저장하면 여기에 기록돼요" );

	t->a = a;
	t->commits_only = commits_only;
	t->expanded = g_hash_table_new_full( g_str_hash, g_str_equal, g_free, lss_null );
	/// 개발용: MYVCS_SCREENSHOT_SELECT=c2 / s8 / o 이면 처음부터 그 행을 고른다 (스크린샷 확인용)
	t->selected = g_strdup( g_getenv( "MYVCS_SCREENSHOT_SELECT" ) );
	t->root = root;
	t->list = GTK_LIST_BOX( list );
	t->scroll = GTK_SCROLLED_WINDOW( scroll );
	t->hint = hint;

	gtk_list_box_set_selection_mode( GTK_LIST_BOX( list ), GTK_SELECTION_SINGLE );
	gtk_list_box_set_filter_func( GTK_LIST_BOX( list ), gv_filter, t, lss_null );
	gtk_list_box_set_header_func( GTK_LIST_BOX( list ), gv_header, t, lss_null );
	gtk_widget_add_css_class( list, "navigation-sidebar" );
	gtk_widget_add_css_class( list, "timeline" );
	g_signal_connect( list, "row-selected", G_CALLBACK( gv_on_row_selected ), t );
	g_signal_connect( a->views, "notify::visible-child-name", G_CALLBACK( gv_on_tab_changed ), t );

	gtk_scrolled_window_set_policy( GTK_SCROLLED_WINDOW( scroll ), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC );
	gtk_scrolled_window_set_child( GTK_SCROLLED_WINDOW( scroll ), list );
	gtk_widget_set_vexpand( scroll, TRUE );

	gtk_widget_add_css_class( hint, "dim-label" );
	gtk_widget_add_css_class( hint, "tl-hint" );
	gtk_widget_set_visible( hint, FALSE );

	gtk_box_append( GTK_BOX( root ), scroll );
	gtk_box_append( GTK_BOX( root ), hint );
	g_object_set_data_full( G_OBJECT( root ), "gv-timeline", t, gv_timeline_free );
	gv_app_add_refresh( a, gv_timeline_refresh, t );
	return root;
}
