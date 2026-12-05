#ifndef __MYVCS_GUI_APP_H__
#define __MYVCS_GUI_APP_H__

#include <adwaita.h>

#include "../lss_types.h"

#define GV_APP_ID			"kr.ac.yuhan.myvcs"		/// 임시값
#define GV_APP_NAME			"myvcs"

/// 본문 GtkStack 페이지 이름
#define GV_PAGE_START		"start"
#define GV_PAGE_MAIN		"main"
#define GV_PAGE_ERROR		"error"

/// 화면 모듈들이 공유하는 앱 상태. 이후 Task 에서 필드를 추가한다
typedef struct gv_app
{
	AdwApplication*		app;
	GtkWindow*			win;
	AdwHeaderBar*		header;
	AdwToastOverlay*	toasts;
	GtkStack*			pages;
} gv_app;

/// 창 아래쪽에 짧은 알림을 띄운다
extern void		gv_app_toast( gv_app* a, lss_cstr text );

#endif	/// #ifndef __MYVCS_GUI_APP_H__
