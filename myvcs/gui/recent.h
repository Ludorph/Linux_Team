#ifndef __MYVCS_GUI_RECENT_H__
#define __MYVCS_GUI_RECENT_H__

/// 폴더 관련 GTK 없는 도우미: 최근 폴더 목록과 "이 폴더를 열면 무슨 일이 생기나" 조사

#include "../core/myvcs.h"

#define GV_RECENT_MAX			5			/// 최근 폴더 최대 개수
#define GV_PROBE_COUNT_MAX		10000		/// 파일 수는 여기까지만 센다 (홈 폴더 같은 큰 폴더 보호)

/// 최근 폴더 목록 (최신순). 지금 없는 폴더는 뺀다. 파일이 없으면 빈 배열.
/// 반환은 lss_null 로 끝나는 배열이고 g_strfreev 로 해제
extern lss_str*		gv_recent_load( lss_cstr ini_path );
/// root 를 맨 앞에 넣는다 (중복 제거, GV_RECENT_MAX 초과분 삭제). ini 의 부모 폴더가 없으면 만든다
extern lss_i32		gv_recent_push( lss_cstr ini_path, lss_cstr root );

typedef struct gv_folder_info
{
	lss_str		repo_root;		/// 이 폴더 또는 상위 폴더의 저장소 루트, 없으면 lss_null (g_free)
	lss_u32		file_count;		/// 저장소가 없을 때 c0 에 들어갈 파일 수 (무시 대상·심볼릭 링크·큰 파일 제외)
	lss_bool	count_capped;	/// GV_PROBE_COUNT_MAX 에서 세기를 멈췄다
	lss_bool	remote_fs;		/// Windows 드라이브, VirtualBox 공유 폴더 등 inotify 가 동작하지 않는 파일 시스템
} gv_folder_info;

/// 폴더를 고른 뒤 열기/새로 만들기를 정하려고 조사한다. 폴더가 아니면 -1 (errno ENOTDIR 등)
extern lss_i32		gv_folder_probe( lss_cstr path, gv_folder_info* out );
extern void			gv_folder_info_clear( gv_folder_info* info );

#endif	/// #ifndef __MYVCS_GUI_RECENT_H__
