#ifndef __MYVCS_GUI_APP_H__
#define __MYVCS_GUI_APP_H__

#include <adwaita.h>

#include "../lss_types.h"
#include "model.h"

#define GV_APP_ID			"kr.ac.yuhan.myvcs"		/// 임시값
#define GV_APP_NAME			"myvcs"

/// 본문 GtkStack 페이지 이름
#define GV_PAGE_START		"start"
#define GV_PAGE_MAIN		"main"
#define GV_PAGE_ERROR		"error"

typedef struct gv_app gv_app;

/// 모델이 다시 읽힌 뒤 불리는 화면 갱신 함수 (Task 5~9 의 화면 모듈이 등록한다)
typedef void ( *gv_refresh_fn )( gv_app* a, lss_ptr ud );
/// 목록에서 행을 골랐을 때 (row 가 lss_null 이면 선택 없음). row 는 다음 reload 전까지 유효
typedef void ( *gv_select_fn )( gv_app* a, const gv_row* row );

/// 화면 모듈들이 공유하는 앱 상태
struct gv_app
{
	AdwApplication*		app;

	/// 창 (window.c)
	GtkWindow*			win;
	AdwHeaderBar*		header;
	AdwWindowTitle*		title;
	AdwToastOverlay*	toasts;
	GtkStack*			pages;
	AdwStatusPage*		error_page;
	GtkWidget*			error_retry;

	/// 헤더: 가운데는 페이지에 따라 창 제목 ↔ 탭 전환, 오른쪽은 실시간 표시와 커밋하기
	GtkStack*			title_stack;
	AdwViewStack*		views;				/// 타임라인 / 커밋 / 변경사항
	GtkWidget*			live_pill;
	GtkWidget*			live_dot;
	GtkLabel*			live_label;
	GtkWidget*			commit_btn;

	/// 배너와 요약 카드
	AdwBanner*			pending_banner;
	AdwBanner*			warn_banner;
	GtkLabel*			card_commits;
	GtkLabel*			card_pending;
	GtkLabel*			card_tracked;
	GtkLabel*			card_last;
	guint				clock_src;			/// "마지막 변경 N분 전" 을 30초마다 다시 쓴다

	/// 화면 모듈이 채우는 빈 자리 (Task 6, 7, 9)
	GtkBox*				timeline_slot;
	GtkBox*				commits_slot;
	GtkBox*				changes_slot;
	GtkBox*				detail_slot;
	gv_select_fn		on_select;			/// 상세 패널(Task 7)이 등록한다

	/// 시작 화면과 폴더 메뉴 (start.c)
	lss_str				recent_path;		/// 최근 폴더 ini (XDG 설정 폴더/myvcs/recent.ini)
	GtkWidget*			recent_group;
	GtkListBox*			recent_list;
	GtkMenuButton*		folder_btn;

	/// 열린 저장소 (main.c)
	lss_str				root;				/// 마지막으로 열려고 한 폴더 (다시 시도용)
	gv_model*			model;
	mv_watcher*			watcher;
	guint				fd_src;				/// inotify fd 감시 소스
	guint				flush_src;			/// 디바운스 마감 타이머
	guint				refresh_idle;		/// 화면 갱신 예약 (여러 스냅샷 → 1회)
	lss_bool			starting;			/// watch_start 의 시작 스캔 중
	GArray*				refreshers;			/// struct gv_refresher
};

/// main.c
extern lss_i32		gv_app_open_repo( gv_app* a, lss_cstr root );
extern void			gv_app_close_repo( gv_app* a );
extern void			gv_app_refresh( gv_app* a );
extern void			gv_app_add_refresh( gv_app* a, gv_refresh_fn fn, lss_ptr ud );

/// start.c
extern GtkWidget*	gv_start_page_new( gv_app* a );
extern void			gv_start_refresh( gv_app* a );
extern void			gv_start_pick_folder( gv_app* a );
/// 고른 폴더를 조사해서 저장소가 있으면 열고(상위 폴더 저장소 포함), 없으면 새로 시작할지 묻는다
extern void			gv_app_choose_folder( gv_app* a, lss_cstr path );
extern void			gv_start_install_actions( gv_app* a );
extern GtkWidget*	gv_folder_button_new( gv_app* a );
extern void			gv_folder_button_update( gv_app* a );

/// timeline.c - 타임라인 탭(commits_only = lss_false)과 커밋 탭(lss_true)이 같은 코드를 쓴다
extern GtkWidget*	gv_timeline_new( gv_app* a, lss_bool commits_only );

/// changes.c - 변경사항 탭 (마지막 커밋 이후 바뀐 파일, 탭 배지에 개수)
extern GtkWidget*	gv_changes_new( gv_app* a );

/// diffview.c - 오른쪽 상세 패널. a->detail_slot 을 만든 뒤 부르고, a->on_select 를 등록한다
extern GtkWidget*	gv_detail_new( gv_app* a );
/// 변경사항 탭(Task 9): 마지막 커밋 → 지금 디스크. ch 가 lss_null 이면 빈 상태
extern void			gv_detail_show_change( gv_app* a, const mv_change* ch );

/// window.c
extern void			gv_window_build( gv_app* a );
extern void			gv_window_show_page( gv_app* a, lss_cstr name );
/// 오류 페이지. retry 가 lss_true 면 "다시 시도" 버튼을 보인다
extern void			gv_window_show_error( gv_app* a, lss_cstr title, lss_cstr desc, lss_bool retry );
/// 창 아래쪽에 짧은 알림을 띄운다
extern void			gv_app_toast( gv_app* a, lss_cstr text );
/// 경고 (감시 폴더 수 초과, Windows 드라이브·VirtualBox 공유 폴더 등). 헤더 아래 경고 배너에 보인다
extern void			gv_app_warn( gv_app* a, lss_cstr text );
/// 커밋하기 버튼·배너·단축키가 부른다. 미커밋이 없으면 토스트로 안내 (커밋 창은 Task 8)
extern void			gv_app_request_commit( gv_app* a );
/// 상세 패널의 "이 버전으로 복원": path 를 스냅샷 seq 의 내용으로 (확인 창을 거친다)
extern void			gv_app_request_restore( gv_app* a, lss_cstr path, lss_u32 seq );

/// dialogs.c
/// 커밋 창. 대기 중인 변경을 먼저 기록하고, 그래도 미커밋이 없으면 토스트로 안내만 한다
extern void			gv_dialog_commit( gv_app* a );
/// 복원 확인 창 → 복원 → "실행 취소" 토스트 (10초)
extern void			gv_dialog_restore( gv_app* a, lss_cstr path, lss_u32 seq );
/// 개발용: MYVCS_DEBUG_ACTION 에 따라 창을 열거나 자동으로 조작한다 (스크린샷 확인용)
extern void			gv_dialogs_debug( gv_app* a );

#endif	/// #ifndef __MYVCS_GUI_APP_H__
