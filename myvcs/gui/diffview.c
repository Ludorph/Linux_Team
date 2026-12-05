/// 오른쪽 상세 패널: 고른 항목의 diff, 커밋에 든 파일 목록, "현재와 비교", "이 버전으로 복원"
#define G_LOG_DOMAIN "myvcs"

#include <string.h>

#include <adwaita.h>

#include "app.h"

#define GV_DIFF_MAX_LINES	5000	/// 이보다 긴 diff 는 앞부분만 넣는다
#define GV_DIFF_CONTEXT		3		/// 바뀐 줄 앞뒤로 남기는 같은 줄 수

/// diff 를 만들 대상 한 개. 모델의 행 포인터는 reload 때 사라지므로 필요한 값을 복사해 둔다
typedef enum gv_dv_source_types
{
	GV_DV_SNAPSHOT = 0,			/// 스냅샷 하나: gv_diff_snapshot( seq )
	GV_DV_HASHES,				/// 커밋의 파일: base_hash → cur_hash
	GV_DV_DISK					/// 변경사항 탭: base_hash → 지금 디스크
} gv_dv_source;

typedef struct gv_dv_file
{
	gv_dv_source	source;
	lss_i8			status;		/// 'A' 'M' 'D' 'R', 스냅샷은 이벤트에 맞춰 정한다
	lss_str			path;
	lss_str			old_path;	/// 이름 변경만
	lss_u32			seq;		/// SNAPSHOT: 그 seq, HASHES: last_seq (복원할 버전)
	lss_i8			a_hash[ MV_HASH_LEN + 1 ];
	lss_i8			b_hash[ MV_HASH_LEN + 1 ];	/// 이 버전의 해시 ("현재와 비교" 기준), 삭제면 "-"
} gv_dv_file;

typedef struct gv_diffview
{
	gv_app*			a;
	GtkStack*		stack;			/// "empty" ↔ "detail"
	GtkLabel*		title;
	GtkLabel*		badge;
	GtkLabel*		meta;
	GtkWidget*		files_scroll;
	GtkListBox*		files;
	GtkLabel*		notice;			/// 새 파일이에요 / 삭제된 파일이에요 / 바이너리 ...
	GtkTextView*	text;
	GtkTextBuffer*	buf;
	GtkWidget*		compare_btn;
	GtkWidget*		restore_btn;

	lss_str			key;			/// 지금 보이는 항목 ("c3", "s12", "o", "w:path")
	GArray*			list;			/// gv_dv_file
	lss_i32			current;		/// list 에서 고른 파일, 없으면 -1
	lss_bool		to_disk;		/// "현재와 비교" 켜짐
	lss_bool		filling;		/// 파일 목록을 채우는 중에는 선택 신호를 무시한다
} gv_diffview;

/// ---- 파일 목록 데이터 ----

static void gv_dv_file_clear( lss_ptr p )
{
	gv_dv_file* f = p;

	g_free( f->path );
	g_free( f->old_path );
}

static lss_i8 gv_status_of_event( mv_event ev )
{
	switch( ev )
	{
	case MV_EV_CREATE:		return 'A';
	case MV_EV_DELETE:		return 'D';
	case MV_EV_RENAME:		return 'R';
	default:				return 'M';
	}
}

static void gv_add_snapshot( gv_diffview* d, const mv_snapshot* s )
{
	gv_dv_file f;

	memset( &f, 0, sizeof( f ) );
	f.source = GV_DV_SNAPSHOT;
	f.status = gv_status_of_event( s->event );
	f.path = g_strdup( s->path );
	f.old_path = g_strdup( s->old_path );
	f.seq = s->seq;
	g_strlcpy( f.b_hash, s->hash, sizeof( f.b_hash ) );
	g_array_append_val( d->list, f );
}

static void gv_add_change( gv_diffview* d, const mv_change* c, gv_dv_source source )
{
	gv_dv_file f;

	memset( &f, 0, sizeof( f ) );
	f.source = source;
	f.status = (lss_i8)c->status;
	f.path = g_strdup( c->path );
	f.old_path = g_strdup( c->old_path );
	f.seq = c->last_seq;
	g_strlcpy( f.a_hash, c->base_hash, sizeof( f.a_hash ) );
	g_strlcpy( f.b_hash, c->cur_hash, sizeof( f.b_hash ) );
	g_array_append_val( d->list, f );
}

static gv_dv_file* gv_current( gv_diffview* d )
{
	if( 0 > d->current || (lss_u32)d->current >= d->list->len )
		return lss_null;
	return &g_array_index( d->list, gv_dv_file, d->current );
}

/// ---- diff 그리기 ----

/// 줄 색은 CSS 변수를 읽을 수 없어서 밝은/어두운 두 벌을 두고 notify::dark 에서 다시 칠한다
static void gv_paint_tags( gv_diffview* d )
{
	lss_bool		dark = adw_style_manager_get_dark( adw_style_manager_get_default( ) ) ? lss_true : lss_false;
	GtkTextTagTable*	tt = gtk_text_buffer_get_tag_table( d->buf );
	GdkRGBA			add, del, dim;

	gdk_rgba_parse( &add, lss_true == dark ? "rgba(38,162,105,0.28)" : "rgba(46,194,126,0.20)" );
	gdk_rgba_parse( &del, lss_true == dark ? "rgba(224,27,36,0.30)" : "rgba(224,27,36,0.14)" );
	gdk_rgba_parse( &dim, lss_true == dark ? "rgba(255,255,255,0.45)" : "rgba(0,0,0,0.42)" );
	g_object_set( gtk_text_tag_table_lookup( tt, "add" ), "paragraph-background-rgba", &add, NULL );
	g_object_set( gtk_text_tag_table_lookup( tt, "del" ), "paragraph-background-rgba", &del, NULL );
	g_object_set( gtk_text_tag_table_lookup( tt, "num" ), "foreground-rgba", &dim, NULL );
	g_object_set( gtk_text_tag_table_lookup( tt, "fold" ), "foreground-rgba", &dim, NULL );
}

static void gv_on_dark_changed( AdwStyleManager* sm, GParamSpec* ps, lss_ptr ud )
{
	( void )sm;
	( void )ps;
	gv_paint_tags( ud );
}

static void gv_insert( gv_diffview* d, lss_cstr text, lss_i64 len, lss_cstr tag )
{
	GtkTextIter end;

	gtk_text_buffer_get_end_iter( d->buf, &end );
	if( lss_null == tag )
		gtk_text_buffer_insert( d->buf, &end, text, (gint)len );
	else
		gtk_text_buffer_insert_with_tags_by_name( d->buf, &end, text, (gint)len, tag, NULL );
}

/// 한 줄: "  12   13 + 내용". 줄 번호가 없는 쪽은 비운다
static void gv_insert_line( gv_diffview* d, const mv_diff_line* l, lss_u32 an, lss_u32 bn, lss_i32 width )
{
	lss_str		num;
	lss_str		body;
	lss_u32		len = l->len;
	lss_i8		mark[ 4 ] = { ' ', l->op, ' ', 0 };
	lss_cstr	tag = '+' == l->op ? "add" : ( '-' == l->op ? "del" : lss_null );
	GString*	line = g_string_new( lss_null );
	GtkTextIter	start;
	GtkTextIter	end;
	gint		off;

	if( 0 < len && '\r' == l->text[ len - 1 ] )
		len--;
	body = g_utf8_make_valid( l->text, len );		/// 텍스트 뷰는 올바른 UTF-8 만 받는다

	{
		lss_str sa = '+' == l->op ? g_strdup( "" ) : g_strdup_printf( "%u", an );	/// 추가 줄엔 이전 번호가 없다
		lss_str sb = '-' == l->op ? g_strdup( "" ) : g_strdup_printf( "%u", bn );	/// 삭제 줄엔 이후 번호가 없다

		num = g_strdup_printf( "%*s %*s", width, sa, width, sb );
		g_free( sa );
		g_free( sb );
	}

	gtk_text_buffer_get_end_iter( d->buf, &start );
	off = gtk_text_iter_get_offset( &start );
	gv_insert( d, num, -1, "num" );
	g_string_append( line, mark );
	g_string_append( line, body );
	g_string_append_c( line, '\n' );
	gv_insert( d, line->str, (lss_i64)line->len, lss_null );
	if( lss_null != tag )
	{
		gtk_text_buffer_get_iter_at_offset( d->buf, &start, off );
		gtk_text_buffer_get_end_iter( d->buf, &end );
		gtk_text_buffer_apply_tag_by_name( d->buf, tag, &start, &end );
	}
	g_string_free( line, TRUE );
	g_free( body );
	g_free( num );
}

static lss_i32 gv_digits( lss_u32 v )
{
	lss_i32 n = 1;

	while( 10 <= v )
	{
		v /= 10;
		n++;
	}
	return n;
}

/// diff 본문을 채운다. 같은 줄이 길게 이어지면 앞뒤 3줄만 남기고 "… N줄 같음" 으로 접는다
static void gv_render( gv_diffview* d, const gv_diff_doc* doc )
{
	const mv_diff*	df = &doc->diff;
	lss_u32			i;
	lss_u32			an = 0;
	lss_u32			bn = 0;
	lss_u32			shown = 0;
	lss_u32			changed = 0;
	lss_i32			width;
	lss_str			s;

	gtk_text_buffer_set_text( d->buf, "", 0 );
	for( i = 0; i < df->count; i++ )
	{
		if( ' ' != df->lines[ i ].op )
			changed++;
		if( '+' != df->lines[ i ].op )
			an++;
		if( '-' != df->lines[ i ].op )
			bn++;
	}
	width = gv_digits( an > bn ? an : bn );
	if( 0 == changed )
	{
		gv_dv_file* f = gv_current( d );

		/// 이름만 바꾼 스냅샷은 옛 경로의 직전 버전과 내용이 같다
		gv_insert( d, lss_false == d->to_disk && lss_null != f && 'R' == f->status
			? "이름만 바뀌었고 내용은 같아요\n" : "바뀐 내용이 없어요\n", -1, "fold" );
		return;
	}

	an = 0;
	bn = 0;
	for( i = 0; i < df->count; )
	{
		const mv_diff_line* l = &df->lines[ i ];

		if( ' ' == l->op )
		{
			/// 같은 줄 덩어리 [i, j)
			lss_u32 j = i;
			lss_u32 keep_head;
			lss_u32 keep_tail;
			lss_u32 k;

			while( j < df->count && ' ' == df->lines[ j ].op )
				j++;
			keep_head = 0 == i ? 0 : GV_DIFF_CONTEXT;				/// 파일 맨 앞이면 앞쪽은 남기지 않는다
			keep_tail = j == df->count ? 0 : GV_DIFF_CONTEXT;		/// 파일 맨 끝이면 뒤쪽은 남기지 않는다
			if( j - i > keep_head + keep_tail + 1 )
			{
				for( k = i; k < i + keep_head; k++ )
				{
					an++;
					bn++;
					gv_insert_line( d, &df->lines[ k ], an, bn, width );
					shown++;
				}
				s = g_strdup_printf( "%*s … %u줄 같음\n", width * 2 + 1, "", j - i - keep_head - keep_tail );
				gv_insert( d, s, -1, "fold" );
				g_free( s );
				shown++;
				an += j - i - keep_head - keep_tail;
				bn += j - i - keep_head - keep_tail;
				i = j - keep_tail;
				for( k = i; k < j; k++ )
				{
					an++;
					bn++;
					gv_insert_line( d, &df->lines[ k ], an, bn, width );
					shown++;
				}
				i = j;
				continue;
			}
		}
		if( '+' != l->op )
			an++;
		if( '-' != l->op )
			bn++;
		gv_insert_line( d, l, an, bn, width );
		shown++;
		i++;
		if( GV_DIFF_MAX_LINES <= shown && i < df->count )
		{
			g_debug( "detail: %u lines shown, %u omitted", shown, df->count - i );
			s = g_strdup_printf( "\n나머지 %u줄은 생략했어요\n", df->count - i );
			gv_insert( d, s, -1, "fold" );
			g_free( s );
			break;
		}
	}
}

/// 지금 고른 파일의 diff 를 다시 만든다
static void gv_show_current( gv_diffview* d )
{
	gv_dv_file*	f = gv_current( d );
	gv_diff_doc	doc;
	lss_i32		rc = -1;
	lss_str		msg = lss_null;
	lss_cstr	notice = lss_null;

	memset( &doc, 0, sizeof( doc ) );
	gtk_widget_set_sensitive( d->compare_btn, lss_null != f );
	gtk_widget_set_sensitive( d->restore_btn, lss_null != f );
	gtk_widget_set_tooltip_text( d->restore_btn, lss_null != f ? lss_null : "복원할 파일을 골라 주세요" );
	gtk_button_set_label( GTK_BUTTON( d->compare_btn ),
		lss_true == d->to_disk ? "이전 버전과 비교" : "현재와 비교" );
	if( lss_null == f )
	{
		gtk_text_buffer_set_text( d->buf, "", 0 );
		gtk_widget_set_visible( GTK_WIDGET( d->notice ), FALSE );
		return;
	}

	if( GV_DV_DISK == f->source )
		rc = gv_diff_to_disk( d->a->model, f->a_hash, f->path, &doc );
	else if( lss_true == d->to_disk )
		rc = gv_diff_to_disk( d->a->model, f->b_hash, f->path, &doc );
	else if( GV_DV_SNAPSHOT == f->source )
		rc = gv_diff_snapshot( d->a->model, f->seq, &doc );
	else
		rc = gv_diff_hashes( d->a->model, f->a_hash, f->b_hash, &doc );

	if( -1 == rc )
	{
		msg = gv_errno_message( errno );
		gtk_text_buffer_set_text( d->buf, msg, -1 );
		gtk_label_set_text( d->notice, "이 버전을 읽지 못했어요" );
		gtk_widget_set_visible( GTK_WIDGET( d->notice ), TRUE );
		g_debug( "detail: diff failed (%s)", msg );
		g_free( msg );
		return;
	}

	/// 안내 문구: "현재와 비교" 에서는 a = 이 버전, b = 지금 디스크
	if( lss_true == doc.diff.binary )
		notice = "바이너리 파일이라 미리볼 수 없어요";
	else if( lss_true == doc.a_missing && lss_true == doc.b_missing )
		notice = "두 쪽 모두 파일이 없어요";
	else if( lss_true == doc.a_missing )
		notice = ( lss_true == d->to_disk && GV_DV_DISK != f->source ) ? "이 버전에서는 파일이 없었어요" : "새 파일이에요";
	else if( lss_true == doc.b_missing )
		notice = lss_true == d->to_disk ? "지금은 파일이 없어요" : "삭제된 파일이에요";
	if( lss_null == notice && lss_true == d->to_disk )
		msg = g_strdup_printf( "#%u 버전(빨강)과 지금 파일(초록)을 비교하고 있어요", f->seq );
	gtk_label_set_text( d->notice, lss_null != notice ? notice : ( lss_null != msg ? msg : "" ) );
	gtk_widget_set_visible( GTK_WIDGET( d->notice ), lss_null != notice || lss_null != msg );

	if( lss_true == doc.diff.binary )
		gtk_text_buffer_set_text( d->buf, "", 0 );
	else
		gv_render( d, &doc );
	g_debug( "detail: %s %s, %u lines%s%s", lss_true == d->to_disk ? "disk" : "diff", f->path,
		doc.diff.count, lss_null != notice ? ", " : "", lss_null != notice ? notice : "" );
	g_free( msg );
	gv_diff_doc_free( &doc );
}

/// ---- 파일 목록 위젯 ----

static GtkWidget* gv_file_row( const gv_dv_file* f )
{
	GtkWidget*	row = gtk_list_box_row_new( );
	GtkWidget*	box = gtk_box_new( GTK_ORIENTATION_HORIZONTAL, 8 );
	lss_i8		st[ 2 ] = { f->status, 0 };
	GtkWidget*	badge = gtk_label_new( st );
	GtkWidget*	path;
	lss_str		cls = g_strdup_printf( "st-%c", g_ascii_tolower( f->status ) );
	lss_str		text;

	if( 'R' == f->status && lss_null != f->old_path )
		text = g_strdup_printf( "%s → %s", f->old_path, f->path );
	else
		text = g_strdup( f->path );
	path = gtk_label_new( text );
	gtk_label_set_xalign( GTK_LABEL( path ), 0 );
	gtk_label_set_ellipsize( GTK_LABEL( path ), PANGO_ELLIPSIZE_MIDDLE );
	gtk_widget_set_hexpand( path, TRUE );
	gtk_widget_add_css_class( badge, "st-badge" );
	gtk_widget_add_css_class( badge, cls );
	gtk_box_append( GTK_BOX( box ), badge );
	gtk_box_append( GTK_BOX( box ), path );
	gtk_widget_add_css_class( box, "dv-file" );
	gtk_list_box_row_set_child( GTK_LIST_BOX_ROW( row ), box );
	g_free( cls );
	g_free( text );
	return row;
}

static void gv_on_file_selected( GtkListBox* list, GtkListBoxRow* row, lss_ptr ud )
{
	gv_diffview* d = ud;

	( void )list;
	if( lss_true == d->filling )
		return;
	d->current = lss_null != row ? gtk_list_box_row_get_index( row ) : -1;
	gv_show_current( d );
}

/// list 를 채운 뒤 부른다. 같은 경로의 파일이 있으면 그 파일을, 없으면 첫 파일을 고른다
static void gv_fill_files( gv_diffview* d, lss_bool show_list, lss_cstr keep_path )
{
	lss_u32 i;

	d->filling = lss_true;
	gtk_list_box_remove_all( d->files );
	d->current = 0 < d->list->len ? 0 : -1;
	for( i = 0; i < d->list->len; i++ )
	{
		gv_dv_file* f = &g_array_index( d->list, gv_dv_file, i );

		gtk_list_box_append( d->files, gv_file_row( f ) );
		if( lss_null != keep_path && 0 == strcmp( keep_path, f->path ) )
			d->current = (lss_i32)i;
	}
	if( 0 <= d->current )
		gtk_list_box_select_row( d->files, gtk_list_box_get_row_at_index( d->files, d->current ) );
	gtk_widget_set_visible( d->files_scroll, lss_true == show_list );
	d->filling = lss_false;
}

/// ---- 항목 표시 ----

static void gv_set_header( gv_diffview* d, lss_cstr title, lss_cstr badge, lss_cstr meta )
{
	gtk_label_set_text( d->title, title );
	gtk_label_set_text( d->badge, badge );
	gtk_label_set_text( d->meta, meta );
	gtk_stack_set_visible_child_name( d->stack, "detail" );
}

static void gv_clear( gv_diffview* d )
{
	g_clear_pointer( &d->key, g_free );
	g_array_set_size( d->list, 0 );
	d->current = -1;
	d->to_disk = lss_false;
	gtk_stack_set_visible_child_name( d->stack, "empty" );
}

static lss_str gv_row_key( const gv_row* r )
{
	switch( r->kind )
	{
	case GV_ROW_COMMIT:		return g_strdup_printf( "c%u", r->commit->id );
	case GV_ROW_SNAPSHOT:	return g_strdup_printf( "s%u", r->snap->seq );
	default:				return g_strdup( "o" );
	}
}

/// 타임라인·커밋 탭에서 행을 골랐을 때 (a->on_select)
static void gv_on_select( gv_app* a, const gv_row* r )
{
	gv_diffview*	d = g_object_get_data( G_OBJECT( a->detail_slot ), "gv-diffview" );
	lss_str			key;
	lss_str			keep = lss_null;
	lss_str			when;
	lss_str			badge;
	lss_str			meta;
	lss_bool		same;

	if( lss_null == d )
		return;
	if( lss_null == r || lss_null == a->model )
	{
		gv_clear( d );
		return;
	}

	key = gv_row_key( r );
	same = lss_null != d->key && 0 == strcmp( key, d->key ) ? lss_true : lss_false;
	if( lss_true == same && GV_ROW_OFFLINE != r->kind )
	{
		/// 갱신 때 같은 행이 다시 선택된 것: 기록은 바뀌지 않으니 "현재와 비교" 중일 때만 다시 그린다
		g_free( key );
		if( lss_true == d->to_disk )
			gv_show_current( d );
		return;
	}
	if( lss_true == same && lss_null != gv_current( d ) )
		keep = g_strdup( gv_current( d )->path );
	else
	{
		/// 개발용: MYVCS_SCREENSHOT_FILE=경로(커밋 안 파일 고르기), MYVCS_SCREENSHOT_COMPARE=1("현재와 비교")
		keep = g_strdup( g_getenv( "MYVCS_SCREENSHOT_FILE" ) );
		d->to_disk = lss_null != g_getenv( "MYVCS_SCREENSHOT_COMPARE" ) ? lss_true : lss_false;
	}

	g_free( d->key );
	d->key = key;
	g_array_set_size( d->list, 0 );
	when = gv_format_relative( r->time, g_get_real_time( ) / G_USEC_PER_SEC );

	switch( r->kind )
	{
	case GV_ROW_COMMIT:
	{
		mv_change*	ch = lss_null;
		lss_u32		n = 0;
		lss_u32		i;

		if( 0 == gv_model_commit_files( a->model, r->commit->id, &ch, &n ) )
		{
			for( i = 0; i < n; i++ )
				gv_add_change( d, &ch[ i ], GV_DV_HASHES );
			log_changes_free( ch, n );
		}
		badge = g_strdup_printf( "c%u", r->commit->id );
		meta = g_strdup_printf( "파일 %u개 · %s", n, when );
		gv_set_header( d, r->commit->message, badge, meta );
		gv_fill_files( d, lss_true, keep );
		break;
	}
	case GV_ROW_OFFLINE:
	{
		const gv_row*	rows;
		lss_u32			n;
		lss_u32			i;
		lss_i32			me;

		rows = gv_model_rows( a->model, &n );
		me = (lss_i32)( r - rows );
		for( i = 0; i < n; i++ )
			if( me == rows[ i ].parent && lss_null != rows[ i ].snap )
				gv_add_snapshot( d, rows[ i ].snap );
		badge = g_strdup( "꺼진 동안" );
		meta = g_strdup_printf( "파일 %u개 · %s", d->list->len, when );
		gv_set_header( d, "앱이 꺼져 있는 동안 바뀐 파일", badge, meta );
		gv_fill_files( d, lss_true, keep );
		break;
	}
	case GV_ROW_SNAPSHOT:
	default:
		gv_add_snapshot( d, r->snap );
		badge = g_strdup_printf( "#%u %s", r->snap->seq, gv_event_label( r->snap->event ) );
		if( MV_EV_RENAME == r->snap->event && lss_null != r->snap->old_path )
			meta = g_strdup_printf( "%s에서 이름 변경 · %s", r->snap->old_path, when );
		else if( MV_EV_RESTORE == r->snap->event )
			meta = g_strdup_printf( "#%u 버전으로 복원 · %s", r->snap->restore_from, when );
		else
			meta = g_strdup( when );
		gv_set_header( d, r->snap->path, badge, meta );
		gv_fill_files( d, lss_false, lss_null );
		break;
	}
	gtk_widget_set_visible( d->compare_btn, TRUE );
	gtk_widget_set_visible( d->restore_btn, TRUE );
	gtk_button_set_label( GTK_BUTTON( d->restore_btn ), "이 버전으로 복원" );
	gv_show_current( d );

	g_free( keep );
	g_free( when );
	g_free( badge );
	g_free( meta );
}

void gv_detail_show_change( gv_app* a, const mv_change* ch )
{
	gv_diffview*	d = g_object_get_data( G_OBJECT( a->detail_slot ), "gv-diffview" );
	lss_str			title;
	lss_str			meta;
	lss_u32			base;

	if( lss_null == d )
		return;
	if( lss_null == ch || lss_null == a->model )
	{
		gv_clear( d );
		return;
	}
	g_free( d->key );
	d->key = g_strdup_printf( "w:%s", ch->path );
	d->to_disk = lss_false;
	g_array_set_size( d->list, 0 );
	gv_add_change( d, ch, GV_DV_DISK );
	/// "마지막 커밋으로 되돌리기" 는 그 파일을 마지막 커밋 시점 버전으로 복원한다.
	/// 추가된 파일은 되돌릴 버전이 없고, 이름 변경은 옛 경로를 다시 만들어야 해서 버튼을 숨긴다
	base = MV_CH_ADDED == ch->status || MV_CH_RENAMED == ch->status ? 0 : gv_model_base_seq( a->model, ch->path );
	g_array_index( d->list, gv_dv_file, 0 ).seq = base;

	if( MV_CH_RENAMED == ch->status && lss_null != ch->old_path )
		title = g_strdup_printf( "%s → %s", ch->old_path, ch->path );
	else
		title = g_strdup( ch->path );
	meta = g_strdup_printf( "마지막 커밋 → 지금 · 스냅샷 %u개", ch->snapshot_count );
	gv_set_header( d, title, gv_status_label( ch->status ), meta );
	gv_fill_files( d, lss_false, lss_null );
	gtk_widget_set_visible( d->compare_btn, FALSE );		/// 이미 지금 디스크와 비교하고 있다
	gtk_widget_set_visible( d->restore_btn, 0 != base );
	gtk_button_set_label( GTK_BUTTON( d->restore_btn ), "마지막 커밋으로 되돌리기" );
	gv_show_current( d );
	g_free( title );
	g_free( meta );
}

/// ---- 버튼 ----

static void gv_on_compare( GtkButton* btn, lss_ptr ud )
{
	gv_diffview* d = ud;

	( void )btn;
	d->to_disk = lss_true == d->to_disk ? lss_false : lss_true;
	gv_show_current( d );
}

static void gv_on_restore( GtkButton* btn, lss_ptr ud )
{
	gv_diffview*	d = ud;
	gv_dv_file*		f = gv_current( d );
	lss_str			path;

	( void )btn;
	if( lss_null == f )
		return;
	path = g_strdup( f->path );				/// 복원 뒤 갱신으로 목록이 바뀔 수 있다
	gv_app_request_restore( d->a, path, f->seq );
	g_free( path );
}

/// ---- 만들기 ----

static void gv_diffview_free( lss_ptr p )
{
	gv_diffview* d = p;

	g_signal_handlers_disconnect_by_data( adw_style_manager_get_default( ), d );
	g_free( d->key );
	g_array_unref( d->list );
	g_free( d );
}

GtkWidget* gv_detail_new( gv_app* a )
{
	gv_diffview*	d = g_new0( gv_diffview, 1 );
	GtkWidget*		stack = gtk_stack_new( );
	GtkWidget*		empty = adw_status_page_new( );
	GtkWidget*		box = gtk_box_new( GTK_ORIENTATION_VERTICAL, 0 );
	GtkWidget*		head = gtk_box_new( GTK_ORIENTATION_VERTICAL, 4 );
	GtkWidget*		metas = gtk_box_new( GTK_ORIENTATION_HORIZONTAL, 8 );
	GtkWidget*		text_scroll = gtk_scrolled_window_new( );
	GtkWidget*		buttons = gtk_box_new( GTK_ORIENTATION_HORIZONTAL, 8 );
	GtkWidget*		w;

	d->a = a;
	d->list = g_array_new( FALSE, TRUE, sizeof( gv_dv_file ) );
	g_array_set_clear_func( d->list, gv_dv_file_clear );
	d->current = -1;
	d->stack = GTK_STACK( stack );

	/// 빈 상태
	adw_status_page_set_icon_name( ADW_STATUS_PAGE( empty ), "document-open-recent-symbolic" );
	adw_status_page_set_description( ADW_STATUS_PAGE( empty ), "왼쪽에서 항목을 골라 주세요" );
	gtk_widget_add_css_class( empty, "compact" );
	gtk_widget_add_css_class( empty, "dim-label" );

	/// 머리: 제목 / [배지] 부가 정보
	w = gtk_label_new( "" );
	d->title = GTK_LABEL( w );
	gtk_label_set_xalign( d->title, 0 );
	gtk_label_set_ellipsize( d->title, PANGO_ELLIPSIZE_MIDDLE );
	gtk_widget_add_css_class( w, "dv-title" );
	gtk_box_append( GTK_BOX( head ), w );
	w = gtk_label_new( "" );
	d->badge = GTK_LABEL( w );
	gtk_widget_add_css_class( w, "dv-badge" );
	gtk_box_append( GTK_BOX( metas ), w );
	w = gtk_label_new( "" );
	d->meta = GTK_LABEL( w );
	gtk_label_set_xalign( d->meta, 0 );
	gtk_label_set_ellipsize( d->meta, PANGO_ELLIPSIZE_END );
	gtk_widget_add_css_class( w, "dim-label" );
	gtk_box_append( GTK_BOX( metas ), w );
	gtk_box_append( GTK_BOX( head ), metas );
	gtk_widget_add_css_class( head, "dv-head" );
	gtk_box_append( GTK_BOX( box ), head );

	/// 커밋에 든 파일 목록 (스냅샷 하나일 때는 숨긴다)
	w = gtk_list_box_new( );
	d->files = GTK_LIST_BOX( w );
	gtk_list_box_set_selection_mode( d->files, GTK_SELECTION_BROWSE );
	gtk_widget_add_css_class( w, "boxed-list" );
	g_signal_connect( w, "row-selected", G_CALLBACK( gv_on_file_selected ), d );
	d->files_scroll = gtk_scrolled_window_new( );
	gtk_scrolled_window_set_child( GTK_SCROLLED_WINDOW( d->files_scroll ), w );
	gtk_scrolled_window_set_policy( GTK_SCROLLED_WINDOW( d->files_scroll ), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC );
	gtk_scrolled_window_set_propagate_natural_height( GTK_SCROLLED_WINDOW( d->files_scroll ), TRUE );
	gtk_scrolled_window_set_max_content_height( GTK_SCROLLED_WINDOW( d->files_scroll ), 180 );
	gtk_widget_add_css_class( d->files_scroll, "dv-files" );
	gtk_box_append( GTK_BOX( box ), d->files_scroll );

	/// 안내 문구 + diff 본문
	w = gtk_label_new( "" );
	d->notice = GTK_LABEL( w );
	gtk_label_set_xalign( d->notice, 0 );
	gtk_widget_add_css_class( w, "dv-notice" );
	gtk_box_append( GTK_BOX( box ), w );

	w = gtk_text_view_new( );
	d->text = GTK_TEXT_VIEW( w );
	d->buf = gtk_text_view_get_buffer( d->text );
	gtk_text_view_set_editable( d->text, FALSE );
	gtk_text_view_set_cursor_visible( d->text, FALSE );
	gtk_text_view_set_monospace( d->text, TRUE );
	gtk_text_view_set_wrap_mode( d->text, GTK_WRAP_NONE );
	gtk_text_view_set_left_margin( d->text, 8 );
	gtk_text_view_set_right_margin( d->text, 8 );
	gtk_widget_add_css_class( w, "dv-text" );
	gtk_text_buffer_create_tag( d->buf, "add", NULL );
	gtk_text_buffer_create_tag( d->buf, "del", NULL );
	gtk_text_buffer_create_tag( d->buf, "num", NULL );
	gtk_text_buffer_create_tag( d->buf, "fold", "style", PANGO_STYLE_ITALIC, NULL );
	gv_paint_tags( d );
	g_signal_connect( adw_style_manager_get_default( ), "notify::dark", G_CALLBACK( gv_on_dark_changed ), d );
	gtk_scrolled_window_set_child( GTK_SCROLLED_WINDOW( text_scroll ), w );
	gtk_widget_set_vexpand( text_scroll, TRUE );
	gtk_widget_add_css_class( text_scroll, "dv-scroll" );
	gtk_box_append( GTK_BOX( box ), text_scroll );

	/// 아래 버튼 줄
	d->compare_btn = gtk_button_new_with_label( "현재와 비교" );
	gtk_widget_set_tooltip_text( d->compare_btn, "이 버전과 지금 디스크의 파일을 비교해요" );
	g_signal_connect( d->compare_btn, "clicked", G_CALLBACK( gv_on_compare ), d );
	d->restore_btn = gtk_button_new_with_label( "이 버전으로 복원" );
	g_signal_connect( d->restore_btn, "clicked", G_CALLBACK( gv_on_restore ), d );
	gtk_widget_set_halign( buttons, GTK_ALIGN_END );
	gtk_widget_add_css_class( buttons, "dv-buttons" );
	gtk_box_append( GTK_BOX( buttons ), d->compare_btn );
	gtk_box_append( GTK_BOX( buttons ), d->restore_btn );
	gtk_box_append( GTK_BOX( box ), buttons );

	gtk_stack_add_named( d->stack, empty, "empty" );
	gtk_stack_add_named( d->stack, box, "detail" );
	gtk_stack_set_visible_child_name( d->stack, "empty" );
	gtk_widget_set_vexpand( stack, TRUE );
	gtk_widget_set_hexpand( stack, TRUE );

	g_object_set_data_full( G_OBJECT( a->detail_slot ), "gv-diffview", d, gv_diffview_free );
	a->on_select = gv_on_select;
	return stack;
}
