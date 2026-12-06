#ifndef __MYVCS_GUI_MODEL_H__
#define __MYVCS_GUI_MODEL_H__

/// GUI 모델 계층. GTK 를 쓰지 않으므로 tests/unit 에서 화면 없이 테스트한다.
/// 화면은 여기서 받은 데이터를 그리기만 하고, 판단은 이 계층에 둔다.

#include "../core/myvcs.h"

typedef enum gv_row_kinds
{
	GV_ROW_COMMIT = 0,
	GV_ROW_SNAPSHOT,
	GV_ROW_OFFLINE				/// "앱이 꺼져 있는 동안 바뀐 파일 N개" 묶음
} gv_row_kind;

/// 타임라인 한 줄. 최신이 앞. 포인터는 다음 gv_model_reload 전까지 유효
typedef struct gv_row
{
	gv_row_kind			kind;
	const mv_snapshot*	snap;		/// SNAPSHOT: 그 스냅샷, OFFLINE: 묶음의 가장 최근 스냅샷
	const mv_commit*	commit;		/// COMMIT 만
	lss_u32				count;		/// COMMIT: 포함 파일 수, OFFLINE: 묶인 스냅샷 수
	lss_i32				parent;		/// 접혀서 아래에 표시될 부모 행 인덱스(커밋 또는 OFFLINE), 없으면 -1
	lss_i64				time;
} gv_row;

typedef struct gv_summary
{
	lss_u32		commits;		/// c0 포함
	lss_u32		pending;		/// 마지막 커밋 이후 스냅샷 수
	lss_u32		changed;		/// 마지막 커밋 이후 실제로 바뀐 파일 수 (고쳤다가 되돌린 파일은 빠진다)
	lss_u32		tracked;		/// 현재 추적 중인(삭제 아님) 파일 수
	lss_i64		last_change;	/// 마지막 스냅샷 시각, 없으면 0
} gv_summary;

/// diff 한 장. a = 이전, b = 이후. 없는 쪽은 길이 0
typedef struct gv_diff_doc
{
	lss_str		a;
	lss_u64		alen;
	lss_str		b;
	lss_u64		blen;
	lss_bool	a_missing;		/// 이전 버전 없음(새 파일)
	lss_bool	b_missing;		/// 이후 버전 없음(삭제)
	mv_diff		diff;			/// diff.binary 이면 lines 없음
} gv_diff_doc;

typedef struct gv_model gv_model;

/// 실패 시 lss_null. errno: ENOENT(저장소 없음), EWOULDBLOCK(다른 myvcs 가 잠금)
extern gv_model*		gv_model_open( lss_cstr root, lss_bool writable );
extern void				gv_model_close( gv_model* m );
extern myvcs_repo*		gv_model_repo( gv_model* m );
extern lss_cstr			gv_model_root( const gv_model* m );

/// log 를 다시 읽어 행과 요약을 새로 만든다
extern lss_i32			gv_model_reload( gv_model* m );
/// watch_start 의 시작 스캔 중 on_snapshot 에서 호출: 이 seq 를 OFFLINE 묶음에 넣는다 (세션 동안만 기억)
extern void				gv_model_mark_offline( gv_model* m, lss_u32 seq );

extern const gv_row*	gv_model_rows( const gv_model* m, lss_u32* count );
/// seq 의 스냅샷 (커밋 레코드나 없는 seq 면 lss_null). 다음 gv_model_reload 전까지 유효
extern const mv_snapshot*	gv_model_snapshot( const gv_model* m, lss_u32 seq );
/// 마지막 커밋 시점의 path 버전(스냅샷 seq). 그때 없었거나 삭제 상태였으면 0 ("마지막 커밋으로 되돌리기")
extern lss_u32			gv_model_base_seq( const gv_model* m, lss_cstr path );
extern gv_summary		gv_model_summary( const gv_model* m );
/// 결과는 log_changes_free 로 해제
extern lss_i32			gv_model_pending( gv_model* m, mv_change** out, lss_u32* count );
extern lss_i32			gv_model_commit_files( gv_model* m, lss_u32 commit_id, mv_change** out, lss_u32* count );

/// 스냅샷 하나의 diff: 직전 버전 → 그 스냅샷 (rename 은 old_path 의 직전 버전)
extern lss_i32			gv_diff_snapshot( gv_model* m, lss_u32 seq, gv_diff_doc* out );
/// 두 해시 비교. "" 또는 "-" 는 없음으로 본다 (커밋 파일 diff: base_hash → cur_hash)
extern lss_i32			gv_diff_hashes( gv_model* m, lss_cstr a_hash, lss_cstr b_hash, gv_diff_doc* out );
/// 해시 → 현재 디스크 (변경사항 탭: base_hash → 디스크, "현재와 비교": 스냅샷 해시 → 디스크)
extern lss_i32			gv_diff_to_disk( gv_model* m, lss_cstr a_hash, lss_cstr path, gv_diff_doc* out );
extern void				gv_diff_doc_free( gv_diff_doc* d );

/// 대기 중인 디바운스를 먼저 기록(w 가 lss_null 이 아니면 watch_flush( w, INT64_MAX ))한 뒤 커밋.
/// 반환: 새 커밋 id. -1 이면 errno EINVAL(메시지가 비었거나 공백뿐),
/// ENOENT(커밋할 변경 없음: 스냅샷이 있어도 바뀐 파일이 없으면 여기에 해당)
extern lss_i32			gv_commit( gv_model* m, mv_watcher* w, lss_cstr message );
/// restore_file 래퍼. 실행 취소는 gv_restore( m, path, backup, lss_null )
extern lss_i32			gv_restore( gv_model* m, lss_cstr path, lss_u32 seq, lss_u32* out_backup );

/// 화면 문구 (반환 문자열은 g_free 로 해제)
extern lss_str			gv_format_relative( lss_i64 t, lss_i64 now );	/// 방금 / N분 전 / N시간 전 / 어제 HH:MM / M월 D일
extern lss_str			gv_format_day( lss_i64 t, lss_i64 now );		/// 오늘 / 어제 / M월 D일 (요일)
extern lss_str			gv_format_moment( lss_i64 t, lss_i64 now );	/// 오늘 14:20 / 어제 09:05 / 11월 3일 10:00 (복원 확인 문구)
extern lss_cstr			gv_event_label( mv_event ev );					/// 기준 상태 / 새 파일 / 자동 저장 / 삭제 / 이름 변경 / 복원
extern lss_cstr			gv_status_label( mv_change_status st );			/// 추가 / 수정 / 삭제 / 이름 변경
extern lss_str			gv_errno_message( lss_i32 err );				/// EWOULDBLOCK → "다른 myvcs가 이 저장소를 쓰고 있어요" 등

#endif	/// #ifndef __MYVCS_GUI_MODEL_H__
