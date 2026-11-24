#ifndef __MYVCS_H__
#define __MYVCS_H__

#include "../lss_types.h"
#include "version.h"

#define MV_DIR                  ".myvcs"
#define MV_HASH_LEN             40
#define MV_FORMAT_VERSION       VERSION_MAKER( 1, 0, 0, 0 )
#define MV_DEFAULT_DEBOUNCE_MS  300
#define MV_DEFAULT_MAX_FILE_MB  10

typedef enum mv_event_types
{
	MV_EV_BASELINE = 0,
	MV_EV_CREATE,
	MV_EV_MODIFY,
	MV_EV_DELETE,
	MV_EV_RENAME,
	MV_EV_RESTORE
} mv_event;

typedef struct mv_snapshot
{
	lss_u32		seq;
	lss_i64		time;
	mv_event	event;
	lss_str		path;
	lss_str		old_path;					/// MV_EV_RENAME 만, 나머지 lss_null
	lss_u32		restore_from;				/// MV_EV_RESTORE 만
	lss_i8		hash[ MV_HASH_LEN + 1 ];	/// 삭제는 "-"
} mv_snapshot;

typedef struct mv_commit
{
	lss_u32		seq;
	lss_i64		time;
	lss_u32		id;
	lss_u32		first_seq;
	lss_u32		last_seq;
	lss_str		message;
} mv_commit;

typedef enum mv_entry_kinds { MV_ENTRY_SNAPSHOT = 0, MV_ENTRY_COMMIT } mv_entry_kind;

typedef struct mv_entry
{
	mv_entry_kind	kind;
	union { mv_snapshot snap; mv_commit commit; };
} mv_entry;

typedef struct mv_log
{
	mv_entry*	entries;		/// seq 오름차순
	lss_u32		count;
} mv_log;

typedef enum mv_change_status_types
{
	MV_CH_ADDED = 'A', MV_CH_MODIFIED = 'M', MV_CH_DELETED = 'D', MV_CH_RENAMED = 'R'
} mv_change_status;

typedef struct mv_change
{
	mv_change_status	status;
	lss_str				path;
	lss_str				old_path;					/// RENAMED 만
	lss_i8				base_hash[ MV_HASH_LEN + 1 ];	/// 범위 시작 전 해시, 없으면 ""
	lss_i8				cur_hash[ MV_HASH_LEN + 1 ];	/// 범위 끝 해시, 삭제면 "-"
	lss_u32				snapshot_count;
	lss_u32				last_seq;
} mv_change;

/// op: ' ' '+' '-'. text 는 diff_buffers 에 넘긴 호출자의 a/b 버퍼 안을 가리킨다. diff_free 전까지 두 버퍼를 살려 둘 것
typedef struct mv_diff_line { lss_i8 op; lss_cstr text; lss_u32 len; } mv_diff_line;
typedef struct mv_diff { mv_diff_line* lines; lss_u32 count; lss_bool binary; } mv_diff;

typedef struct mv_ignore mv_ignore;
typedef struct myvcs_repo myvcs_repo;
typedef struct mv_watcher mv_watcher;

typedef void ( *mv_snapshot_fn )( const mv_snapshot* snap, lss_ptr ud );
typedef struct mv_callbacks
{
	mv_snapshot_fn	on_snapshot;		/// snap 의 문자열은 콜백 안에서만 유효. restore_file, log_append_commit 은 부르지 않는다
	void			( *on_error )( lss_cstr message, lss_ptr ud );
	lss_ptr			ud;
} mv_callbacks;

/// ignore.c
extern mv_ignore*	ignore_new( lss_cstr root );
extern lss_bool		ignore_match( const mv_ignore* ig, lss_cstr rel_path );
extern void			ignore_free( mv_ignore* ig );

/// repo.c
extern lss_i32		repo_create( lss_cstr root );
extern myvcs_repo*	repo_open( lss_cstr root, lss_bool writable );
extern void			repo_close( myvcs_repo* repo );
extern lss_cstr		repo_root( const myvcs_repo* repo );
extern lss_i32		repo_abs_path( const myvcs_repo* repo, lss_cstr rel, lss_str out, lss_u32 size );
extern lss_i32		repo_find_root( lss_cstr start, lss_str out, lss_u32 size );
extern lss_u32		repo_debounce_ms( const myvcs_repo* repo );
extern lss_u64		repo_max_file_bytes( const myvcs_repo* repo );
extern lss_bool		repo_on_remote_fs( lss_cstr root );

/// log.c - 쓰기와 상태
extern lss_i32		log_append_snapshot( myvcs_repo* repo, mv_event ev, lss_cstr path, lss_cstr aux, lss_cstr hash );
/// on_snapshot 콜백을 부르지 않는다. 호출자가 화면을 직접 새로 고친다
extern lss_i32		log_append_commit( myvcs_repo* repo, lss_cstr message, lss_bool allow_empty );
extern lss_cstr		log_state_hash( const myvcs_repo* repo, lss_cstr path );
extern lss_i32		log_state_seq( const myvcs_repo* repo, lss_cstr path );
extern void			log_state_foreach( const myvcs_repo* repo, lss_cstr prefix,
						void ( *fn )( lss_cstr path, lss_cstr hash, lss_ptr ud ), lss_ptr ud );
/// log.c - 읽기와 질의
extern lss_i32		log_load( const myvcs_repo* repo, mv_log* out );
extern void			log_free( mv_log* log );
extern const mv_snapshot*	log_find_snapshot( const mv_log* log, lss_u32 seq );
/// before_seq 보다 앞선 path 의 마지막 해시(없으면 "", 삭제·이름 바뀜이면 "-").
/// MV_EV_RENAME 스냅샷의 직전 버전은 snap->path 가 아니라 snap->old_path 로 물어야 한다
extern lss_i32		log_prev_hash( const mv_log* log, lss_cstr path, lss_u32 before_seq, lss_str out_hex );
extern lss_i32		log_pending( const mv_log* log, mv_change** out, lss_u32* count );
extern lss_i32		log_commit_changes( const mv_log* log, lss_u32 commit_id, mv_change** out, lss_u32* count );
extern void			log_changes_free( mv_change* changes, lss_u32 count );

/// store.c
extern lss_i32		store_hash_file( lss_cstr abs_path, lss_str out_hex );
extern lss_i32		store_put( myvcs_repo* repo, lss_cstr abs_path, lss_str out_hex );
extern lss_i32		store_read( const myvcs_repo* repo, lss_cstr hex, lss_str* out_buf, lss_u64* out_len );
extern lss_i32		store_write_to( const myvcs_repo* repo, lss_cstr hex, lss_cstr abs_dest );

/// snapshot.c
/// 반환 1 기록함, 0 변화 없음(또는 무시 대상·일반 파일 아님·크기 초과), -1 오류.
/// out->path 는 정적 버퍼를 가리키며 다음 snapshot_path/snapshot_rescan 호출 전까지만 유효(out->old_path 는 항상 lss_null)
extern lss_i32		snapshot_path( myvcs_repo* repo, const mv_ignore* ig, lss_cstr rel, lss_bool baseline, mv_snapshot* out );
extern lss_i32		snapshot_rescan( myvcs_repo* repo, const mv_ignore* ig, lss_bool baseline, mv_snapshot_fn fn, lss_ptr ud );
extern lss_i32		myvcs_init( lss_cstr root );

/// diff.c
extern lss_bool		diff_is_binary( lss_cstr buf, lss_u64 len );
extern lss_i32		diff_buffers( lss_cstr a, lss_u64 alen, lss_cstr b, lss_u64 blen, mv_diff* out );
extern void			diff_free( mv_diff* d );

/// restore.c
/// 덮어쓰기 전에 현재 상태를 스냅샷으로 남기고 그 seq 를 out_backup_seq 로 돌려준다(실행 취소용).
/// 기록되지 않은 내용(무시 대상 EPERM, 디렉토리 EISDIR, 일반 파일 아님 EPERM, 크기 초과 EFBIG)은 덮어쓰지 않는다.
/// on_snapshot 콜백을 부르지 않는다. 호출자가 화면을 직접 새로 고친다
extern lss_i32		restore_file( myvcs_repo* repo, const mv_ignore* ig, lss_cstr path, lss_u32 from_seq, lss_u32* out_backup_seq );

/// watch.c
extern lss_i64		mv_now_ms( void );
extern mv_watcher*	watch_start( myvcs_repo* repo, const mv_callbacks* cb );
extern lss_i32		watch_fd( const mv_watcher* w );
extern lss_i32		watch_handle_events( mv_watcher* w, lss_i64 now_ms );
extern lss_i32		watch_timeout_ms( const mv_watcher* w, lss_i64 now_ms );
extern lss_i32		watch_flush( mv_watcher* w, lss_i64 now_ms );
extern lss_u32		watch_dir_count( const mv_watcher* w );
extern void			watch_stop( mv_watcher* w );

#endif	/// #ifndef __MYVCS_H__
