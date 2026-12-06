/// 시작 화면, 폴더 선택 흐름(열기 / 새로 시작 확인), 헤더의 폴더 메뉴
#define G_LOG_DOMAIN "myvcs"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <adwaita.h>

#include "app.h"
#include "recent.h"

/// ---- 폴더를 고른 뒤 ----

static void gv_on_init_response( AdwAlertDialog* dialog, lss_cstr response, lss_ptr ud )
{
	gv_app*		a = ud;
	lss_cstr	path = g_object_get_data( G_OBJECT( dialog ), "path" );
	lss_str		msg;

	g_debug( "init dialog response: %s", response );
	if( 0 != g_strcmp0( response, "start" ) || lss_null == path )
		return;
	if( -1 == myvcs_init( path ) )
	{
		msg = gv_errno_message( errno );
		gv_app_toast( a, msg );
		g_free( msg );
		return;
	}
	if( 0 == gv_app_open_repo( a, path ) )
		gv_app_toast( a, "버전 기록을 시작했어요" );
}

/// 저장소가 없는 폴더: 무엇이 일어날지 알려 주고 확인을 받는다
static void gv_confirm_init( gv_app* a, lss_cstr path, const gv_folder_info* info )
{
	AdwDialog*	dialog;
	GString*	body = g_string_new( lss_null );
	lss_str		name = g_path_get_basename( path );
	lss_str		heading = g_strdup_printf( "%s에서 버전 기록을 시작할까요?", name );

	if( lss_true == info->count_capped )
		g_string_append_printf( body, "파일이 %u개가 넘어요. 홈 폴더처럼 큰 폴더라면 프로젝트 폴더를 골라 주세요.",
			GV_PROBE_COUNT_MAX );
	else if( 0 == info->file_count )
		g_string_append( body, "빈 폴더예요. 앞으로 저장하는 파일부터 기록해요." );
	else
		g_string_append_printf( body, "지금 있는 파일 %u개를 첫 버전(c0)으로 저장하고, "
			"이후 저장할 때마다 자동으로 기록해요.", info->file_count );
	if( lss_true == info->remote_fs )
		g_string_append( body, "\n\n이 폴더는 Windows 드라이브 또는 VirtualBox 공유 폴더라 변경을 감지하지 못할 수 있어요." );
	g_string_append_printf( body, "\n\n%s", path );

	dialog = adw_alert_dialog_new( heading, body->str );
	adw_alert_dialog_add_responses( ADW_ALERT_DIALOG( dialog ), "cancel", "취소", "start", "시작하기", NULL );	/// 끝 표시는 포인터
	adw_alert_dialog_set_response_appearance( ADW_ALERT_DIALOG( dialog ), "start", ADW_RESPONSE_SUGGESTED );
	adw_alert_dialog_set_default_response( ADW_ALERT_DIALOG( dialog ), "start" );
	adw_alert_dialog_set_close_response( ADW_ALERT_DIALOG( dialog ), "cancel" );
	g_object_set_data_full( G_OBJECT( dialog ), "path", g_strdup( path ), g_free );
	g_signal_connect( dialog, "response", G_CALLBACK( gv_on_init_response ), a );

	g_debug( "init dialog: %s files=%u capped=%d remote=%d", path, info->file_count,
		info->count_capped, info->remote_fs );
	adw_dialog_present( dialog, GTK_WIDGET( a->win ) );

	g_string_free( body, TRUE );
	g_free( name );
	g_free( heading );
}

void gv_app_choose_folder( gv_app* a, lss_cstr path )
{
	gv_folder_info	info;
	char			real[ PATH_MAX ];
	lss_str			msg;

	do
	{
		if( lss_null != a && lss_null != path && '\0' != path[ 0 ] )
			break;
		return;
	} while( lss_false );

	if( -1 == gv_folder_probe( path, &info ) )
	{
		lss_i32 err = errno;

		msg = ENOTDIR == err ? g_strdup( "폴더가 아니에요" ) : gv_errno_message( err );
		gv_app_toast( a, msg );
		g_free( msg );
		return;
	}
	if( lss_null == info.repo_root )
	{
		gv_confirm_init( a, lss_null != realpath( path, real ) ? real : path, &info );
		gv_folder_info_clear( &info );
		return;
	}
	if( 0 == gv_app_open_repo( a, info.repo_root )
		&& lss_null != realpath( path, real ) && 0 != strcmp( real, info.repo_root ) )
		gv_app_toast( a, "상위 폴더의 저장소를 열었어요" );
	gv_folder_info_clear( &info );
}

static void gv_on_folder_selected( GObject* src, GAsyncResult* res, lss_ptr ud )
{
	gv_app*		a = ud;
	GError*		err = lss_null;
	GFile*		file = gtk_file_dialog_select_folder_finish( GTK_FILE_DIALOG( src ), res, &err );
	lss_str		path;

	if( lss_null == file )
	{
		if( lss_null != err && !g_error_matches( err, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED ) )
			gv_app_toast( a, "폴더를 고르지 못했어요" );
		g_clear_error( &err );
		return;
	}
	path = g_file_get_path( file );
	if( lss_null == path )
		gv_app_toast( a, "이 위치는 열 수 없어요" );	/// 원격 위치 등 로컬 경로가 없는 경우
	else
		gv_app_choose_folder( a, path );
	g_free( path );
	g_object_unref( file );
}

void gv_start_pick_folder( gv_app* a )
{
	GtkFileDialog* dialog = gtk_file_dialog_new( );

	gtk_file_dialog_set_title( dialog, "버전을 기록할 폴더 선택" );
	gtk_file_dialog_set_accept_label( dialog, "선택" );
	if( lss_null != a->root )
	{
		GFile* folder = g_file_new_for_path( a->root );

		gtk_file_dialog_set_initial_folder( dialog, folder );
		g_object_unref( folder );
	}
	gtk_file_dialog_select_folder( dialog, a->win, lss_null, gv_on_folder_selected, a );
	g_object_unref( dialog );								/// 진행 중인 작업이 참조를 따로 갖는다
}

/// ---- 시작 화면 ----

static void gv_on_pick_clicked( GtkButton* btn, lss_ptr ud )
{
	( void )btn;
	gv_start_pick_folder( ud );
}

static void gv_on_recent_activated( GtkListBox* box, GtkListBoxRow* row, lss_ptr ud )
{
	lss_cstr path = g_object_get_data( G_OBJECT( row ), "path" );

	( void )box;
	if( lss_null != path )
		gv_app_choose_folder( ud, path );
}

/// "~/projects/demo" 처럼 홈 폴더를 줄여 쓴다
static lss_str gv_pretty_path( lss_cstr path )
{
	lss_cstr	home = g_get_home_dir( );
	size_t		hl = strlen( home );

	if( 0 < hl && 0 == strncmp( path, home, hl ) && ( '/' == path[ hl ] || '\0' == path[ hl ] ) )
		return g_strdup_printf( "~%s", path + hl );
	return g_strdup( path );
}

GtkWidget* gv_start_page_new( gv_app* a )
{
	GtkWidget* page = adw_status_page_new( );
	GtkWidget* clamp = adw_clamp_new( );
	GtkWidget* box = gtk_box_new( GTK_ORIENTATION_VERTICAL, 24 );
	GtkWidget* pick = gtk_button_new_with_label( "폴더 선택" );
	GtkWidget* group = gtk_box_new( GTK_ORIENTATION_VERTICAL, 8 );
	GtkWidget* label = gtk_label_new( "최근 폴더" );
	GtkWidget* list = gtk_list_box_new( );

	adw_status_page_set_icon_name( ADW_STATUS_PAGE( page ), "folder-symbolic" );
	adw_status_page_set_title( ADW_STATUS_PAGE( page ), "버전을 기록할 폴더를 골라 주세요" );
	adw_status_page_set_description( ADW_STATUS_PAGE( page ), "파일을 저장할 때마다 자동으로 기록돼요" );

	gtk_widget_set_halign( pick, GTK_ALIGN_CENTER );
	gtk_widget_add_css_class( pick, "pill" );
	gtk_widget_add_css_class( pick, "suggested-action" );
	g_signal_connect( pick, "clicked", G_CALLBACK( gv_on_pick_clicked ), a );

	gtk_label_set_xalign( GTK_LABEL( label ), 0 );
	gtk_widget_add_css_class( label, "heading" );
	gtk_list_box_set_selection_mode( GTK_LIST_BOX( list ), GTK_SELECTION_NONE );
	gtk_widget_add_css_class( list, "boxed-list" );
	g_signal_connect( list, "row-activated", G_CALLBACK( gv_on_recent_activated ), a );
	gtk_box_append( GTK_BOX( group ), label );
	gtk_box_append( GTK_BOX( group ), list );

	gtk_box_append( GTK_BOX( box ), pick );
	gtk_box_append( GTK_BOX( box ), group );
	adw_clamp_set_maximum_size( ADW_CLAMP( clamp ), 480 );
	adw_clamp_set_child( ADW_CLAMP( clamp ), box );
	adw_status_page_set_child( ADW_STATUS_PAGE( page ), clamp );

	a->recent_group = group;
	a->recent_list = GTK_LIST_BOX( list );
	gv_start_refresh( a );
	return page;
}

void gv_start_refresh( gv_app* a )
{
	lss_str*	list;
	lss_u32		i;

	if( lss_null == a || lss_null == a->recent_list )
		return;
	gtk_list_box_remove_all( a->recent_list );
	list = gv_recent_load( a->recent_path );
	for( i = 0; lss_null != list[ i ]; i++ )
	{
		GtkWidget*	row = adw_action_row_new( );
		lss_str		name = g_path_get_basename( list[ i ] );
		lss_str		pretty = gv_pretty_path( list[ i ] );

		adw_preferences_row_set_use_markup( ADW_PREFERENCES_ROW( row ), FALSE );
		adw_preferences_row_set_title( ADW_PREFERENCES_ROW( row ), name );
		adw_action_row_set_subtitle( ADW_ACTION_ROW( row ), pretty );
		adw_action_row_add_suffix( ADW_ACTION_ROW( row ), gtk_image_new_from_icon_name( "go-next-symbolic" ) );
		gtk_list_box_row_set_activatable( GTK_LIST_BOX_ROW( row ), TRUE );
		g_object_set_data_full( G_OBJECT( row ), "path", g_strdup( list[ i ] ), g_free );
		gtk_list_box_append( a->recent_list, row );
		g_free( name );
		g_free( pretty );
	}
	gtk_widget_set_visible( a->recent_group, 0 < i );
	g_debug( "recent: %u folders", i );
	g_strfreev( list );
}

/// ---- 헤더의 폴더 메뉴 ----

static void gv_act_open_recent( GSimpleAction* act, GVariant* param, lss_ptr ud )
{
	( void )act;
	gv_app_choose_folder( ud, g_variant_get_string( param, lss_null ) );
}

static void gv_act_open_folder( GSimpleAction* act, GVariant* param, lss_ptr ud )
{
	( void )act;
	( void )param;
	gv_start_pick_folder( ud );
}

static void gv_act_show_folder( GSimpleAction* act, GVariant* param, lss_ptr ud )
{
	gv_app*				a = ud;
	GFile*				folder;
	GtkFileLauncher*	launcher;

	( void )act;
	( void )param;
	if( lss_null == a->model )
		return;
	folder = g_file_new_for_path( gv_model_root( a->model ) );
	launcher = gtk_file_launcher_new( folder );
	gtk_file_launcher_launch( launcher, a->win, lss_null, lss_null, lss_null );
	g_object_unref( launcher );
	g_object_unref( folder );
}

static void gv_act_commit( GSimpleAction* act, GVariant* param, lss_ptr ud )
{
	( void )act;
	( void )param;
	gv_app_request_commit( ud );
}

/// Ctrl+1/2/3: 탭 전환 (저장소가 열려 있을 때만)
static void gv_act_tab( GSimpleAction* act, GVariant* param, lss_ptr ud )
{
	gv_app*		a = ud;
	lss_cstr	name = g_variant_get_string( param, lss_null );

	( void )act;
	if( lss_null == a->model || lss_null == a->views )
		return;
	if( lss_null == adw_view_stack_get_child_by_name( a->views, name ) )
		return;
	adw_view_stack_set_visible_child_name( a->views, name );
}

void gv_start_install_actions( gv_app* a )
{
	static const GActionEntry entries[] =
	{
		{ .name = "open-recent", .activate = gv_act_open_recent, .parameter_type = "s" },
		{ .name = "open-folder", .activate = gv_act_open_folder },
		{ .name = "show-folder", .activate = gv_act_show_folder },
		{ .name = "commit", .activate = gv_act_commit },
		{ .name = "tab", .activate = gv_act_tab, .parameter_type = "s" },
	};
	/// 액셀 배열은 lss_null 이 아니라 NULL 로 끝낸다 (포인터 배열의 끝 표시)
	static const lss_cstr open_accels[] = { "<Control>o", NULL };
	static const lss_cstr commit_accels[] = { "<Control>Return", "<Control>KP_Enter", NULL };
	static const lss_cstr tab1[] = { "<Control>1", NULL };
	static const lss_cstr tab2[] = { "<Control>2", NULL };
	static const lss_cstr tab3[] = { "<Control>3", NULL };
	GtkApplication* app = GTK_APPLICATION( a->app );

	g_action_map_add_action_entries( G_ACTION_MAP( a->app ), entries, G_N_ELEMENTS( entries ), a );
	gtk_application_set_accels_for_action( app, "app.open-folder", open_accels );
	gtk_application_set_accels_for_action( app, "app.commit", commit_accels );
	gtk_application_set_accels_for_action( app, "app.tab::timeline", tab1 );
	gtk_application_set_accels_for_action( app, "app.tab::commits", tab2 );
	gtk_application_set_accels_for_action( app, "app.tab::changes", tab3 );
	/// Ctrl+? 와 win.show-help-overlay 는 GtkApplication 이 리소스의 gtk/help-overlay.ui 로 붙여 준다
}

GtkWidget* gv_folder_button_new( gv_app* a )
{
	GtkWidget* btn = gtk_menu_button_new( );

	gtk_menu_button_set_always_show_arrow( GTK_MENU_BUTTON( btn ), TRUE );
	gtk_widget_set_tooltip_text( btn, "폴더" );
	a->folder_btn = GTK_MENU_BUTTON( btn );
	gv_folder_button_update( a );
	return btn;
}

/// 열린 폴더 이름과 메뉴(최근 폴더, 다른 폴더 열기, 폴더 위치 열기)를 다시 만든다
void gv_folder_button_update( gv_app* a )
{
	GMenu*		menu;
	GMenu*		recent;
	GMenu*		actions;
	lss_str*	list;
	lss_cstr	cur;
	GAction*	show;
	lss_u32		i;

	if( lss_null == a || lss_null == a->folder_btn )
		return;
	cur = lss_null != a->model ? gv_model_root( a->model ) : lss_null;

	if( lss_null != cur )
	{
		lss_str name = g_path_get_basename( cur );

		gtk_menu_button_set_label( a->folder_btn, name );
		g_free( name );
	}
	else
		gtk_menu_button_set_label( a->folder_btn, "폴더 열기" );

	menu = g_menu_new( );
	recent = g_menu_new( );
	list = gv_recent_load( a->recent_path );
	for( i = 0; lss_null != list[ i ]; i++ )
	{
		lss_str		name;
		lss_str		pretty;
		lss_str		label;
		GMenuItem*	item;

		if( 0 == g_strcmp0( list[ i ], cur ) )
			continue;									/// 지금 열린 폴더는 뺀다
		name = g_path_get_basename( list[ i ] );
		pretty = gv_pretty_path( list[ i ] );
		label = g_strdup_printf( "%s  —  %s", name, pretty );
		item = g_menu_item_new( label, lss_null );
		g_menu_item_set_action_and_target_value( item, "app.open-recent", g_variant_new_string( list[ i ] ) );
		g_menu_append_item( recent, item );
		g_object_unref( item );
		g_free( name );
		g_free( pretty );
		g_free( label );
	}
	g_strfreev( list );
	if( 0 < g_menu_model_get_n_items( G_MENU_MODEL( recent ) ) )
		g_menu_append_section( menu, "최근 폴더", G_MENU_MODEL( recent ) );

	actions = g_menu_new( );
	g_menu_append( actions, "다른 폴더 열기…", "app.open-folder" );
	g_menu_append( actions, "폴더 위치 열기", "app.show-folder" );
	g_menu_append_section( menu, lss_null, G_MENU_MODEL( actions ) );
	{
		GMenu* help = g_menu_new( );

		g_menu_append( help, "키보드 단축키", "win.show-help-overlay" );
		g_menu_append_section( menu, lss_null, G_MENU_MODEL( help ) );
		g_object_unref( help );
	}

	gtk_menu_button_set_menu_model( a->folder_btn, G_MENU_MODEL( menu ) );
	show = g_action_map_lookup_action( G_ACTION_MAP( a->app ), "show-folder" );
	if( lss_null != show )
		g_simple_action_set_enabled( G_SIMPLE_ACTION( show ), lss_null != cur );

	g_object_unref( recent );
	g_object_unref( actions );
	g_object_unref( menu );
}
