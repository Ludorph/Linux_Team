# myvcs 코어 + CLI 구현 계획 (계획 1/2)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** inotify로 파일 변경을 감지해 자동 스냅샷을 남기고, 커밋·diff·파일 단위 복원을 제공하는 C 코어 라이브러리(`libmyvcs.a`)와 CLI(`myvcs`)를 만든다. GUI 없이도 전체 기능을 시연할 수 있어야 한다.

**Architecture:**
- 코어는 GTK를 모르는 정적 라이브러리다. 호출하는 쪽에 inotify fd와 `watch_handle_events()` / `watch_flush()`를 노출하고, 새 스냅샷은 콜백으로 알린다.
- 저장소는 `.myvcs/` 아래에 있다. 내용은 `objects/`에 SHA-1 이름으로 저장하고, 이력은 append-only 텍스트 `log`에 남긴다.
- 메모리에는 경로 → (마지막 해시, 마지막 seq) 상태 테이블을 둔다.
- CLI는 같은 코어를 `poll()` 루프로 구동한다.
- 계획 2(GUI)는 이 계획의 `core/myvcs.h`를 그대로 사용한다.

**Tech Stack:** C11 (gnu11), gcc, GNU make, GLib 2.x (`GChecksum`, `GHashTable`만 사용), Linux inotify, 자체 테스트 하네스(`tests/t.h`), bash

**Spec:** `docs/superpowers/specs/2026-11-24-myvcs-design.md`

## Global Constraints

- 대상: Ubuntu 24.04. 빌드와 테스트는 리눅스(또는 WSL의 리눅스 파일 시스템 `~/`)에서 실행한다. `/mnt/c` 아래에서는 inotify 테스트가 실패한다.
- 의존성: `sudo apt install build-essential pkg-config libglib2.0-dev`. 코어는 GLib 외의 외부 라이브러리를 쓰지 않는다.
- 코드 스타일 (`lss_types.h` 관례)
  - 타입: `lss_i32`, `lss_u32`, `lss_i64`, `lss_u64`, `lss_cstr`, `lss_str`, `lss_ptr`, `lss_bool`(`lss_true`/`lss_false`), `lss_null`
  - 상수를 왼쪽에 둔 비교: `if( -1 == ret )`
  - 주석은 `///`, 괄호 안쪽 공백: `func( a, b )`
  - 파라미터 검사는 `do { ... break; ... return -1; } while( lss_false );` 패턴
  - 반환값: `-1` 실패(errno 설정), `0` 이상 성공
- 경로: 저장소 내부 경로는 항상 루트 기준 상대 경로로 다룬다. 구분자는 `/`, 앞에 `./`나 `/`를 붙이지 않는다(예: `src/main.c`).
- 저장소 구조: `.myvcs/objects/<hash 앞 2자>/<나머지 38자>`, `.myvcs/log`, `.myvcs/config`, `.myvcs/ignore`, `.myvcs/lock`
- log 줄 형식 (탭 구분, 줄 끝 `\n`, 한 줄 = `write()` 1회, `O_APPEND`)
  - `S\t<seq>\t<unix_time>\t<event>\t<path>\t<hash>`
  - `C\t<seq>\t<unix_time>\tc<id>\t<first_seq>..<last_seq>\t<message>`
  - event 문자열: `baseline`, `create`, `modify`, `delete`, `rename:<old_path>`, `restore:<from_seq>`
  - 삭제 스냅샷의 hash는 `-`
  - seq는 1부터 시작하고, S와 C가 같은 번호 공간을 공유한다. 커밋 id는 0부터(`c0`) 시작한다.
- 커밋 범위: 직전 커밋의 `last_seq`보다 큰 S 레코드 전부. 범위가 비면 `first_seq = last_seq + 1` 형태다(예: `1..0`).
- 커밋 메시지와 경로에 들어간 `\t`, `\n`, `\r`는 저장할 때 공백 한 칸으로 바꾼다.
- 기본 무시 규칙: `.myvcs`, `*.swp`, `*.swx`, `*~`, `.goutputstream-*`, `4913`, `.myvcs-tmp-*`
  - 사용자 규칙은 프로젝트 루트의 `.myvcsignore`에 한 줄에 패턴 하나로 쓴다. `#`로 시작하면 주석이다.
  - 패턴이 basename이나 상대 경로 전체, 또는 경로의 어느 디렉토리 이름과 `fnmatch`로 맞으면 무시한다.
- config 기본값: `format=<VERSION_MAKER(1,0,0,0)의 10진수>`, `debounce_ms=300`, `max_file_mb=10`
- 디바운스: 경로별 마지막 이벤트로부터 300ms 동안 조용하면 스냅샷을 만든다.
- 10MB(`max_file_mb`)를 넘는 파일은 스냅샷을 만들지 않는다.
- 심볼릭 링크는 따라가지 않는다(`lstat`).
- 잠금: 쓰기 모드로 열 때 `.myvcs/lock`에 `flock( LOCK_EX | LOCK_NB )`를 건다.
  - 실패하면 errno는 `EWOULDBLOCK`이고, CLI는 `다른 myvcs가 이 저장소를 쓰고 있어요`를 출력한다.
- init: 기존 파일 전체를 `baseline` 스냅샷으로 남기고 곧바로 커밋 `c0`(메시지 `초기 상태`)로 묶는다. 빈 폴더여도 c0를 만든다.
- 사용자에게 보이는 문구는 짧은 존댓말로 쓴다(예: `커밋했어요`, `복원했어요`).

## Review Focus

1. **vim 방식 저장**(원본을 `file~`로 rename → 새 `file` 생성 → 쓰기 → `4913` 생성·삭제)이 `modify` 스냅샷 1개만 만들어야 한다. delete나 create가 끼면 안 된다. → Task 9 `test_watch_vim_style_save`
2. **한글·공백이 들어간 파일명**(`보고서 초안.txt`)이 log 저장·재로드·상태 조회 후에도 그대로여야 한다. → Task 3 `test_log_unicode_space_path`
3. **디스크에서 지워진 하위 디렉토리 안의 파일 복원**은 디렉토리를 다시 만들고 성공해야 한다. → Task 8 `test_restore_into_deleted_dir`
4. **커밋 메시지에 탭·줄바꿈이 섞여도** log 한 줄이 깨지지 않아야 한다. → Task 3 `test_log_commit_message_sanitized`
5. **빈 파일과 바이너리 파일**: 빈 파일은 정상 스냅샷이 되고, NUL 바이트가 있는 파일은 diff에서 `binary`로 표시돼야 한다(크래시 금지). → Task 6 `test_snapshot_empty_file`, Task 7 `test_diff_binary`

---

## 파일 구조

```
myvcs/
├── Makefile
├── lss_types.h            강의 저장소 복사본
├── core/
│   ├── version.h          src4/version.h 복사본 (include 경로만 "../lss_types.h" 유지)
│   ├── myvcs.h            공개 API 전부 (팀 공동 계약)
│   ├── repo_internal.h    struct myvcs_repo 정의 (코어 내부 전용)
│   ├── ignore.c           무시 규칙
│   ├── repo.c             init 디렉토리 생성, open/close, 잠금, config, 경로 유틸, statfs
│   ├── log.c              log 쓰기, 상태 테이블, log 읽기와 질의
│   ├── store.c            해시, objects 저장·읽기
│   ├── snapshot.c         경로 하나 스냅샷, 전체 재스캔, myvcs_init
│   ├── diff.c             줄 단위 diff (LCS)
│   ├── restore.c          파일 단위 복원
│   └── watch.c            inotify, 재귀 watch, 디바운스, rename 짝짓기
├── cli/main.c             myvcs 명령
└── tests/
    ├── t.h                테스트 매크로와 임시 디렉토리 헬퍼
    ├── unit_main.c        스위트 실행기 (인자로 스위트 이름 필터)
    ├── test_ignore.c test_repo_log.c test_store.c test_query.c
    ├── test_snapshot.c test_diff.c test_restore.c test_watch.c
    └── cli_test.sh        CLI 통합 시나리오
```

---

### Task 1: 프로젝트 골격, 공개 헤더, 테스트 하네스

**Files:**
- Create: `myvcs/Makefile`, `myvcs/lss_types.h`, `myvcs/core/version.h`, `myvcs/core/myvcs.h`, `myvcs/core/repo_internal.h`, `myvcs/tests/t.h`, `myvcs/tests/unit_main.c`, `myvcs/.gitignore`

**Interfaces:**
- Produces: `core/myvcs.h` 전체 (아래 코드 블록이 계약이다. 이후 Task는 이 이름과 타입을 그대로 쓴다)
- Produces: `tests/t.h`
  - 매크로: `T_ASSERT( cond )`, `T_ASSERT_STR( a, b )`
  - 헬퍼: `lss_str t_tmpdir( void )`(mkdtemp `/tmp/mvtest-XXXXXX`), `void t_write( lss_cstr path, lss_cstr text )`(부모 디렉토리 자동 생성), `lss_str t_read( lss_cstr path )`(malloc), `lss_str t_join( lss_cstr a, lss_cstr b )`(malloc, `a/b`)
- Produces: 각 테스트 파일은 `void suite_<name>( void )`를 내보낸다. `unit_main.c`가 이를 등록한다. `./tests/unit <name>`은 한 스위트만, 인자가 없으면 전부 실행한다. 실패가 하나라도 있으면 exit 1.

- [ ] **Step 1: 골격 생성**
  - `git init`
  - 디렉토리를 만들고 `lss_types.h`와 `version.h`를 복사한다(`version.h`의 include는 `"../lss_types.h"`).
  - `.gitignore`에 `*.o`, `*.a`, `myvcs`, `tests/unit`을 넣는다.

- [ ] **Step 2: `core/myvcs.h` 작성 (공개 API 계약)**

```c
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

typedef struct mv_diff_line { lss_i8 op; lss_cstr text; lss_u32 len; } mv_diff_line;	/// op: ' ' '+' '-'
typedef struct mv_diff { mv_diff_line* lines; lss_u32 count; lss_bool binary; } mv_diff;

typedef struct mv_ignore mv_ignore;
typedef struct myvcs_repo myvcs_repo;
typedef struct mv_watcher mv_watcher;

typedef void ( *mv_snapshot_fn )( const mv_snapshot* snap, lss_ptr ud );
typedef struct mv_callbacks
{
	mv_snapshot_fn	on_snapshot;		/// snap 의 문자열은 콜백 안에서만 유효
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
extern lss_i32		log_append_commit( myvcs_repo* repo, lss_cstr message, lss_bool allow_empty );
extern lss_cstr		log_state_hash( const myvcs_repo* repo, lss_cstr path );
extern lss_i32		log_state_seq( const myvcs_repo* repo, lss_cstr path );
extern void			log_state_foreach( const myvcs_repo* repo, lss_cstr prefix,
						void ( *fn )( lss_cstr path, lss_cstr hash, lss_ptr ud ), lss_ptr ud );
/// log.c - 읽기와 질의
extern lss_i32		log_load( const myvcs_repo* repo, mv_log* out );
extern void			log_free( mv_log* log );
extern const mv_snapshot*	log_find_snapshot( const mv_log* log, lss_u32 seq );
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
extern lss_i32		snapshot_path( myvcs_repo* repo, const mv_ignore* ig, lss_cstr rel, lss_bool baseline, mv_snapshot* out );
extern lss_i32		snapshot_rescan( myvcs_repo* repo, const mv_ignore* ig, lss_bool baseline, mv_snapshot_fn fn, lss_ptr ud );
extern lss_i32		myvcs_init( lss_cstr root );

/// diff.c
extern lss_bool		diff_is_binary( lss_cstr buf, lss_u64 len );
extern lss_i32		diff_buffers( lss_cstr a, lss_u64 alen, lss_cstr b, lss_u64 blen, mv_diff* out );
extern void			diff_free( mv_diff* d );

/// restore.c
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
```

- [ ] **Step 3: `core/repo_internal.h` 작성**
  - `struct myvcs_repo`
    - `lss_str root`, `lss_str dot_dir`
    - `lss_i32 lock_fd`(-1이면 읽기 전용)
    - `lss_u32 debounce_ms`, `lss_u64 max_file_bytes`
    - `lss_u32 next_seq`, `lss_u32 next_commit_id`, `lss_u32 last_commit_last_seq`
    - `GHashTable* state`: 키는 경로(`g_strdup`), 값은 `struct mv_state { lss_i8 hash[ 41 ]; lss_u32 seq; }`
  - 내부 함수 원형: `lss_i32 log_rebuild_state( myvcs_repo* repo )`. `repo_open`이 호출한다.

- [ ] **Step 4: `tests/t.h`와 `tests/unit_main.c` 작성**
  - 실패 시 `파일:줄: 조건식`을 stderr에 출력하고 전역 `t_fail`을 늘린 뒤 현재 테스트 함수에서 return한다.
  - 테스트 하나 = `static void test_xxx( void )`. 스위트 함수가 `T_RUN( test_xxx )`로 호출한다.
  - 마지막에 `N tests, M failed`를 출력한다.

- [ ] **Step 5: `Makefile` 작성**
  - `CFLAGS = -std=gnu11 -Wall -Wextra -g -I. $(shell pkg-config --cflags glib-2.0)`
  - `LDLIBS = $(shell pkg-config --libs glib-2.0)`
  - 타깃
    - `core/libmyvcs.a`: `core/*.c`
    - `myvcs`: `cli/main.c` + lib
    - `tests/unit`: `tests/*.c` + lib
    - `check`: `./tests/unit && bash tests/cli_test.sh`
    - `clean`
  - 아직 없는 `.c` 파일은 와일드카드라서 빌드에 영향이 없다.

- [ ] **Step 6: 빈 스위트로 빌드 확인**
  - Run: `make tests/unit && ./tests/unit`
  - Expected: `0 tests, 0 failed`, exit 0

- [ ] **Step 7: Commit**

```bash
git add -A && git commit -m "chore: scaffold myvcs core with public API header and test harness"
```

---

### Task 2: 무시 규칙 (`ignore.c`)

**Files:**
- Create: `myvcs/core/ignore.c`
- Test: `myvcs/tests/test_ignore.c` (`suite_ignore`)

**Interfaces:**
- Produces: `ignore_new`, `ignore_match`, `ignore_free` (myvcs.h)

- [ ] **Step 1: 실패하는 테스트 작성**

```c
static void test_ignore_builtin( void )
{
	lss_str root = t_tmpdir( );
	mv_ignore* ig = ignore_new( root );
	T_ASSERT( lss_true  == ignore_match( ig, ".myvcs" ) );
	T_ASSERT( lss_true  == ignore_match( ig, ".myvcs/log" ) );
	T_ASSERT( lss_true  == ignore_match( ig, "src/.main.c.swp" ) );
	T_ASSERT( lss_true  == ignore_match( ig, "main.c~" ) );
	T_ASSERT( lss_true  == ignore_match( ig, "4913" ) );
	T_ASSERT( lss_true  == ignore_match( ig, ".goutputstream-AB12" ) );
	T_ASSERT( lss_true  == ignore_match( ig, "dir/.myvcs-tmp-x1" ) );
	T_ASSERT( lss_false == ignore_match( ig, "main.c" ) );
	T_ASSERT( lss_false == ignore_match( ig, "src/watch.c" ) );
	ignore_free( ig );
}

static void test_ignore_user_file( void )
{
	lss_str root = t_tmpdir( );
	t_write( t_join( root, ".myvcsignore" ), "# comment\nbuild\n*.o\n" );
	mv_ignore* ig = ignore_new( root );
	T_ASSERT( lss_true  == ignore_match( ig, "build/out.txt" ) );
	T_ASSERT( lss_true  == ignore_match( ig, "core/repo.o" ) );
	T_ASSERT( lss_false == ignore_match( ig, "# comment" ) );
	T_ASSERT( lss_false == ignore_match( ig, "core/repo.c" ) );
	ignore_free( ig );
}
```

- [ ] **Step 2: 실패 확인**
  - Run: `make tests/unit && ./tests/unit ignore`
  - Expected: `ignore_new` 미정의로 링크 오류

- [ ] **Step 3: `ignore.c` 구현**
  - 패턴은 기본 목록 + `.myvcsignore`의 줄(빈 줄과 `#` 줄 제외)이다.
  - 매칭: 패턴이 `rel_path`의 각 경로 요소 하나, 또는 `rel_path` 전체와 `fnmatch( pattern, x, 0 )`로 맞으면 무시한다.
  - 파일 읽기는 `open`/`read`를 쓴다.

- [ ] **Step 4: 통과 확인**
  - Run: `./tests/unit ignore`
  - Expected: `2 tests, 0 failed`

- [ ] **Step 5: Commit** — `git commit -am "feat(core): ignore rules"` (새 파일은 `git add`)

---

### Task 3: 저장소와 log 쓰기·상태 (`repo.c`, `log.c` 1부)

**Files:**
- Create: `myvcs/core/repo.c`, `myvcs/core/log.c`
- Test: `myvcs/tests/test_repo_log.c` (`suite_repo_log`)

**Interfaces:**
- Consumes: `repo_internal.h`
- Produces: `repo_*` 전부, `log_append_snapshot`, `log_append_commit`, `log_state_hash`, `log_state_seq`, `log_state_foreach`, 내부 `log_rebuild_state`
  - `log_append_snapshot`의 반환값은 새 seq다. `aux`는 RENAME이면 old_path, RESTORE면 from_seq의 10진 문자열, 나머지는 `lss_null`이다.
  - `log_append_commit`의 반환값은 새 커밋 id다. 범위가 비었고 `allow_empty`가 `lss_false`면 -1, `errno = ENOENT`.
  - `log_state_hash`는 추적 중이 아니거나 삭제됐으면 `lss_null`을 반환한다.
  - `repo_open( root, lss_true )`이 이미 잠겨 있으면 `lss_null`, `errno = EWOULDBLOCK`. `.myvcs`가 없으면 `errno = ENOENT`.

- [ ] **Step 1: 실패하는 테스트 작성**

```c
static void test_repo_create_and_open( void )
{
	lss_str root = t_tmpdir( );
	T_ASSERT( 0 == repo_create( root ) );
	T_ASSERT( -1 == repo_create( root ) && EEXIST == errno );
	myvcs_repo* r = repo_open( root, lss_true );
	T_ASSERT( lss_null != r );
	T_ASSERT( 300 == repo_debounce_ms( r ) );
	T_ASSERT( 10ULL * 1024 * 1024 == repo_max_file_bytes( r ) );
	repo_close( r );
}

static void test_repo_lock_single_writer( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* a = repo_open( root, lss_true );
	T_ASSERT( lss_null == repo_open( root, lss_true ) && EWOULDBLOCK == errno );
	myvcs_repo* ro = repo_open( root, lss_false );
	T_ASSERT( lss_null != ro );
	repo_close( ro ); repo_close( a );
	a = repo_open( root, lss_true ); T_ASSERT( lss_null != a ); repo_close( a );
}

static void test_repo_find_root( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	t_write( t_join( root, "a/b/c.txt" ), "x" );
	lss_i8 out[ 4096 ];
	T_ASSERT( 0 == repo_find_root( t_join( root, "a/b" ), out, sizeof out ) );
	T_ASSERT_STR( root, out );
}

static void test_log_seq_and_state( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	lss_cstr h1 = "1111111111111111111111111111111111111111";
	lss_cstr h2 = "2222222222222222222222222222222222222222";
	T_ASSERT( 1 == log_append_snapshot( r, MV_EV_CREATE, "a.txt", lss_null, h1 ) );
	T_ASSERT( 2 == log_append_snapshot( r, MV_EV_MODIFY, "a.txt", lss_null, h2 ) );
	T_ASSERT_STR( h2, log_state_hash( r, "a.txt" ) );
	T_ASSERT( 2 == log_state_seq( r, "a.txt" ) );
	T_ASSERT( 3 == log_append_snapshot( r, MV_EV_DELETE, "a.txt", lss_null, "-" ) );
	T_ASSERT( lss_null == log_state_hash( r, "a.txt" ) );
	repo_close( r );
	r = repo_open( root, lss_false );		/// 재로드 후에도 같아야 함
	T_ASSERT( lss_null == log_state_hash( r, "a.txt" ) );
	T_ASSERT( 3 == log_state_seq( r, "a.txt" ) );
	repo_close( r );
}

static void test_log_commit_ranges( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	T_ASSERT( 0 == log_append_commit( r, "초기 상태", lss_true ) );		/// 빈 c0
	T_ASSERT( -1 == log_append_commit( r, "nothing", lss_false ) && ENOENT == errno );
	log_append_snapshot( r, MV_EV_CREATE, "a.txt", lss_null, "1111111111111111111111111111111111111111" );
	T_ASSERT( 1 == log_append_commit( r, "first", lss_false ) );
	lss_str text = t_read( t_join( root, ".myvcs/log" ) );
	T_ASSERT( lss_null != strstr( text, "\tc0\t1..0\t초기 상태\n" ) );
	T_ASSERT( lss_null != strstr( text, "\tc1\t2..2\tfirst\n" ) );
	repo_close( r );
}

static void test_log_commit_message_sanitized( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	log_append_commit( r, "line1\nline2\tend", lss_true );
	lss_str text = t_read( t_join( root, ".myvcs/log" ) );
	T_ASSERT( lss_null != strstr( text, "\tline1 line2 end\n" ) );
	repo_close( r );
}

static void test_log_unicode_space_path( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	lss_cstr h = "3333333333333333333333333333333333333333";
	log_append_snapshot( r, MV_EV_CREATE, "문서/보고서 초안.txt", lss_null, h );
	repo_close( r );
	r = repo_open( root, lss_false );
	T_ASSERT_STR( h, log_state_hash( r, "문서/보고서 초안.txt" ) );
	repo_close( r );
}
```

- [ ] **Step 2: 실패 확인**
  - Run: `make tests/unit && ./tests/unit repo_log`
  - Expected: 링크 오류 (`repo_create` 미정의)

- [ ] **Step 3: `repo.c` 구현**
  - `repo_create`
    - `.myvcs/`, `.myvcs/objects/`를 0755로 만든다.
    - `config`에 기본값 3줄(Global Constraints)을 쓴다.
    - `ignore`는 기본 패턴을 한 줄씩, `log`는 빈 파일로 만든다.
    - `.myvcs`가 이미 있으면 -1, `errno = EEXIST`.
  - `repo_open`
    - `realpath`로 루트를 정규화한다.
    - config를 파싱한다(키가 없으면 기본값).
    - writable이면 `open( lock, O_RDWR | O_CREAT, 0644 )` 후 `flock( fd, LOCK_EX | LOCK_NB )`를 건다.
    - 마지막에 `log_rebuild_state`를 호출한다.
  - `repo_find_root`: 시작 경로부터 `/`까지 올라가며 `.myvcs`가 있는 디렉토리를 찾는다.
  - `repo_on_remote_fs`: `statfs`의 `f_type`이 `0x01021997`(V9FS)이면 `lss_true`.

- [ ] **Step 4: `log.c` 1부 구현**
  - `log_append_*`
    - 한 줄을 버퍼에 만든다. 메시지와 경로의 `\t`, `\n`, `\r`는 공백으로 바꾼다.
    - `open( log, O_WRONLY | O_APPEND )` 후 `write()` 1회로 쓴다.
    - 끝나면 상태 테이블과 `next_seq`, `next_commit_id`, `last_commit_last_seq`를 갱신한다.
  - `log_rebuild_state`
    - log 파일을 전부 읽어 줄 단위로 파싱한다.
    - S 줄은 해시 테이블을 갱신하고, C 줄은 커밋 카운터를 갱신한다.
    - rename 줄은 old_path 항목을 지우고 path에 기록한다.
  - `log_state_foreach`: prefix가 `""`면 전체, 아니면 `prefix/`로 시작하는 경로만 콜백한다. 삭제 상태 항목은 건너뛴다.

- [ ] **Step 5: 통과 확인**
  - Run: `./tests/unit repo_log`
  - Expected: `7 tests, 0 failed`

- [ ] **Step 6: Commit** — `git add core/repo.c core/log.c tests/test_repo_log.c && git commit -m "feat(core): repository, lock and append-only log state"`

---

### Task 4: 객체 저장소 (`store.c`)

**Files:**
- Create: `myvcs/core/store.c`
- Test: `myvcs/tests/test_store.c` (`suite_store`)

**Interfaces:**
- Consumes: `repo_*` (Task 3)
- Produces: `store_hash_file`, `store_put`, `store_read`(결과 버퍼는 호출자가 `free()`, 끝에 `\0`을 하나 더 붙여 할당), `store_write_to`

- [ ] **Step 1: 실패하는 테스트 작성**

```c
static void test_store_hash_known_value( void )
{
	lss_str d = t_tmpdir( ); lss_str p = t_join( d, "h.txt" );
	t_write( p, "hello\n" );
	lss_i8 hex[ 41 ];
	T_ASSERT( 0 == store_hash_file( p, hex ) );
	T_ASSERT_STR( "f572d396fae9206628714fb2ce00f72e94f2258f", hex );	/// sha1("hello\n")
}

static void test_store_put_dedup_and_read( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	t_write( t_join( root, "a.txt" ), "hello\n" );
	t_write( t_join( root, "b.txt" ), "hello\n" );
	lss_i8 h1[ 41 ], h2[ 41 ];
	T_ASSERT( 0 == store_put( r, t_join( root, "a.txt" ), h1 ) );
	T_ASSERT( 0 == store_put( r, t_join( root, "b.txt" ), h2 ) );
	T_ASSERT_STR( h1, h2 );
	T_ASSERT( 0 == access( t_join( root, ".myvcs/objects/f5/72d396fae9206628714fb2ce00f72e94f2258f" ), F_OK ) );
	lss_str buf; lss_u64 len;
	T_ASSERT( 0 == store_read( r, h1, &buf, &len ) );
	T_ASSERT( 6 == len && 0 == memcmp( buf, "hello\n", 6 ) );
	free( buf ); repo_close( r );
}

static void test_store_write_to_creates_dirs( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	t_write( t_join( root, "a.txt" ), "v1" );
	lss_i8 h[ 41 ]; store_put( r, t_join( root, "a.txt" ), h );
	T_ASSERT( 0 == store_write_to( r, h, t_join( root, "new/deep/a.txt" ) ) );
	T_ASSERT_STR( "v1", t_read( t_join( root, "new/deep/a.txt" ) ) );
	repo_close( r );
}

static void test_store_empty_file( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	t_write( t_join( root, "e" ), "" );
	lss_i8 h[ 41 ];
	T_ASSERT( 0 == store_put( r, t_join( root, "e" ), h ) );
	T_ASSERT_STR( "da39a3ee5e6b4b0d3255bfef95601890afd80709", h );
	repo_close( r );
}
```

- [ ] **Step 2: 실패 확인**
  - Run: `./tests/unit store`
  - Expected: 링크 오류

- [ ] **Step 3: `store.c` 구현**
  - 해시: `GChecksum( G_CHECKSUM_SHA1 )`에 `read()`로 `PAGESIZE`씩 공급한다.
  - `store_put`: 목적지 객체가 있으면 쓰지 않는다. 없으면 `objects/xx/.myvcs-tmp-XXXXXX`(mkstemp)에 복사한 뒤 `rename`한다.
  - `store_write_to`
    - 부모 디렉토리를 `mkdir -p`처럼 만든다.
    - 같은 디렉토리의 `.myvcs-tmp-XXXXXX`에 쓴 뒤 `rename`한다. 임시 이름은 무시 규칙에 걸리므로 inotify 쪽에서 버려진다.

- [ ] **Step 4: 통과 확인**
  - Run: `./tests/unit store`
  - Expected: `4 tests, 0 failed`

- [ ] **Step 5: Commit** — `git commit -m "feat(core): content-addressed object store"`

---

### Task 5: log 읽기와 질의 (`log.c` 2부)

**Files:**
- Modify: `myvcs/core/log.c`
- Test: `myvcs/tests/test_query.c` (`suite_query`)

**Interfaces:**
- Consumes: Task 3의 `log_append_*`
- Produces
  - `log_load`, `log_free`, `log_find_snapshot`
  - `log_prev_hash`: `before_seq` 미만에서 그 경로의 마지막 해시를 돌려준다. 없으면 `""`, 삭제 상태면 `"-"`.
  - `log_pending`: 마지막 커밋 이후 범위를 경로별로 묶는다.
  - `log_commit_changes`: 지정 커밋 범위를 같은 방식으로 묶는다. 커밋이 없으면 -1, `errno = ENOENT`.
  - `log_changes_free`
- 묶는 규칙
  - `base_hash` = 범위 시작 직전 해시
  - `cur_hash` = 범위 안 마지막 해시
  - `""`(기록 없음)와 `"-"`(삭제됨)는 둘 다 "없음"으로 본다.
  - 상태: rename 레코드가 있으면 R(old_path 포함), base가 없음이면 A, cur가 없음이면 D, 나머지는 M
  - 양쪽이 같으면(둘 다 없음 포함) 결과에서 뺀다. 단 R은 빼지 않는다.
  - 결과는 경로 오름차순으로 정렬한다.

- [ ] **Step 1: 실패하는 테스트 작성**

```c
#define HA "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define HB "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define HC "cccccccccccccccccccccccccccccccccccccccc"

static myvcs_repo* fixture( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	log_append_snapshot( r, MV_EV_BASELINE, "keep.c", lss_null, HA );	/// 1
	log_append_snapshot( r, MV_EV_BASELINE, "gone.c", lss_null, HA );	/// 2
	log_append_commit( r, "초기 상태", lss_true );						/// 3, c0
	log_append_snapshot( r, MV_EV_MODIFY, "keep.c", lss_null, HB );		/// 4
	log_append_snapshot( r, MV_EV_MODIFY, "keep.c", lss_null, HC );		/// 5
	log_append_snapshot( r, MV_EV_DELETE, "gone.c", lss_null, "-" );	/// 6
	log_append_snapshot( r, MV_EV_CREATE, "new.c", lss_null, HB );		/// 7
	log_append_snapshot( r, MV_EV_MODIFY, "flip.c", lss_null, HA );		/// 8 (created)
	log_append_snapshot( r, MV_EV_DELETE, "flip.c", lss_null, "-" );	/// 9 (net: nothing)
	return r;
}

static void test_query_load_and_find( void )
{
	myvcs_repo* r = fixture( ); mv_log lg;
	T_ASSERT( 0 == log_load( r, &lg ) );
	T_ASSERT( 9 == lg.count );
	T_ASSERT( MV_ENTRY_COMMIT == lg.entries[ 2 ].kind && 0 == lg.entries[ 2 ].commit.id );
	const mv_snapshot* s = log_find_snapshot( &lg, 5 );
	T_ASSERT( lss_null != s && MV_EV_MODIFY == s->event );
	T_ASSERT_STR( HC, s->hash );
	T_ASSERT( lss_null == log_find_snapshot( &lg, 3 ) );		/// 커밋 seq
	log_free( &lg ); repo_close( r );
}

static void test_query_prev_hash( void )
{
	myvcs_repo* r = fixture( ); mv_log lg; log_load( r, &lg );
	lss_i8 h[ 41 ];
	T_ASSERT( 0 == log_prev_hash( &lg, "keep.c", 5, h ) ); T_ASSERT_STR( HB, h );
	T_ASSERT( 0 == log_prev_hash( &lg, "new.c", 7, h ) );  T_ASSERT_STR( "", h );
	log_free( &lg ); repo_close( r );
}

static void test_query_pending_summary( void )
{
	myvcs_repo* r = fixture( ); mv_log lg; log_load( r, &lg );
	mv_change* ch; lss_u32 n;
	T_ASSERT( 0 == log_pending( &lg, &ch, &n ) );
	T_ASSERT( 3 == n );												/// flip.c 는 제외
	T_ASSERT_STR( "gone.c", ch[ 0 ].path ); T_ASSERT( MV_CH_DELETED  == ch[ 0 ].status );
	T_ASSERT_STR( "keep.c", ch[ 1 ].path ); T_ASSERT( MV_CH_MODIFIED == ch[ 1 ].status );
	T_ASSERT_STR( HA, ch[ 1 ].base_hash );  T_ASSERT_STR( HC, ch[ 1 ].cur_hash );
	T_ASSERT( 2 == ch[ 1 ].snapshot_count && 5 == ch[ 1 ].last_seq );
	T_ASSERT_STR( "new.c", ch[ 2 ].path );  T_ASSERT( MV_CH_ADDED    == ch[ 2 ].status );
	log_changes_free( ch, n ); log_free( &lg ); repo_close( r );
}

static void test_query_commit_changes( void )
{
	myvcs_repo* r = fixture( );
	log_append_commit( r, "work", lss_false );		/// c1 = 4..9
	mv_log lg; log_load( r, &lg ); mv_change* ch; lss_u32 n;
	T_ASSERT( 0 == log_commit_changes( &lg, 1, &ch, &n ) && 3 == n );
	log_changes_free( ch, n );
	T_ASSERT( 0 == log_pending( &lg, &ch, &n ) && 0 == n );
	T_ASSERT( -1 == log_commit_changes( &lg, 9, &ch, &n ) && ENOENT == errno );
	log_free( &lg ); repo_close( r );
}

static void test_query_rename( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true );
	log_append_snapshot( r, MV_EV_CREATE, "old.c", lss_null, HA );
	log_append_commit( r, "c0", lss_false );
	log_append_snapshot( r, MV_EV_RENAME, "new.c", "old.c", HA );
	mv_log lg; log_load( r, &lg ); mv_change* ch; lss_u32 n;
	log_pending( &lg, &ch, &n );
	T_ASSERT( 1 == n && MV_CH_RENAMED == ch[ 0 ].status );
	T_ASSERT_STR( "new.c", ch[ 0 ].path ); T_ASSERT_STR( "old.c", ch[ 0 ].old_path );
	log_changes_free( ch, n ); log_free( &lg ); repo_close( r );
}
```

- [ ] **Step 2: 실패 확인**
  - Run: `./tests/unit query`
  - Expected: 링크 오류

- [ ] **Step 3: 구현**
  - 파서는 Task 3의 `log_rebuild_state`와 같은 줄 파서를 쓴다. 정적 함수 `parse_line( lss_str line, mv_entry* out )`로 묶어 공유한다.
  - 범위 묶기는 `GHashTable`(경로 → 인덱스)로 한 번 순회한다.
  - rename은 old_path 쪽의 범위 시작 해시를 base로 쓴다. 이름만 바뀌고 내용이 같으면 `base == cur`이지만, R은 결과에서 빼지 않는다.

- [ ] **Step 4: 통과 확인**
  - Run: `./tests/unit query`
  - Expected: `5 tests, 0 failed`

- [ ] **Step 5: Commit** — `git commit -m "feat(core): log queries for pending and commit changes"`

---

### Task 6: 스냅샷과 재스캔, init (`snapshot.c`)

**Files:**
- Create: `myvcs/core/snapshot.c`
- Test: `myvcs/tests/test_snapshot.c` (`suite_snapshot`)

**Interfaces:**
- Consumes: `ignore_*`, `repo_*`, `log_append_snapshot`, `log_append_commit`, `log_state_*`, `store_put`, `store_hash_file`
- Produces
  - `snapshot_path( repo, ig, rel, baseline, out )`
    - 반환: 1 = 스냅샷 생성(`out` 채움, `out` 문자열은 다음 호출 전까지 유효), 0 = 무시·변화 없음·크기 초과, -1 = 오류
    - 디스크에 있으면: 해시가 상태와 같으면 0. 다르면 `baseline`이면 BASELINE, 이전 상태가 없으면 CREATE, 있으면 MODIFY.
    - 디스크에 없고 상태에 있으면 DELETE.
  - `snapshot_rescan( repo, ig, baseline, fn, ud )`
    - 반환값은 만든 스냅샷 수다.
    - 트리를 `opendir`/`readdir`/`lstat`로 순회한다. 무시 대상과 심볼릭 링크는 건너뛴다.
    - 각 디렉토리 안의 항목은 이름 오름차순(`strcmp`)으로 처리해서 seq 순서를 결정적으로 만든다. 테스트가 이 순서에 의존한다.
    - 이어서 `log_state_foreach`로 디스크에 없는 추적 경로를 DELETE로 기록한다.
  - `myvcs_init( root )`: `repo_create` → `repo_open( lss_true )` → `snapshot_rescan( baseline = lss_true )` → `log_append_commit( "초기 상태", lss_true )` → close

- [ ] **Step 1: 실패하는 테스트 작성**

```c
static void test_snapshot_create_modify_same_delete( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	mv_snapshot s;
	t_write( t_join( root, "a.txt" ), "v1" );
	T_ASSERT( 1 == snapshot_path( r, ig, "a.txt", lss_false, &s ) && MV_EV_CREATE == s.event );
	T_ASSERT( 0 == snapshot_path( r, ig, "a.txt", lss_false, &s ) );		/// 같은 내용
	t_write( t_join( root, "a.txt" ), "v2" );
	T_ASSERT( 1 == snapshot_path( r, ig, "a.txt", lss_false, &s ) && MV_EV_MODIFY == s.event );
	unlink( t_join( root, "a.txt" ) );
	T_ASSERT( 1 == snapshot_path( r, ig, "a.txt", lss_false, &s ) && MV_EV_DELETE == s.event );
	T_ASSERT_STR( "-", s.hash );
	T_ASSERT( 0 == snapshot_path( r, ig, "a.txt", lss_false, &s ) );		/// 이미 삭제됨
	ignore_free( ig ); repo_close( r );
}

static void test_snapshot_ignored_and_too_big( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	mv_snapshot s;
	t_write( t_join( root, ".a.txt.swp" ), "x" );
	T_ASSERT( 0 == snapshot_path( r, ig, ".a.txt.swp", lss_false, &s ) );
	lss_i32 fd = open( t_join( root, "big.bin" ), O_WRONLY | O_CREAT, 0644 );
	ftruncate( fd, 11LL * 1024 * 1024 ); close( fd );
	T_ASSERT( 0 == snapshot_path( r, ig, "big.bin", lss_false, &s ) );
	ignore_free( ig ); repo_close( r );
}

static void test_snapshot_empty_file( void )
{
	lss_str root = t_tmpdir( ); repo_create( root );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	mv_snapshot s; t_write( t_join( root, "empty" ), "" );
	T_ASSERT( 1 == snapshot_path( r, ig, "empty", lss_false, &s ) );
	ignore_free( ig ); repo_close( r );
}

static void test_myvcs_init_baseline_and_c0( void )
{
	lss_str root = t_tmpdir( );
	t_write( t_join( root, "a.c" ), "a" ); t_write( t_join( root, "src/b.c" ), "b" );
	T_ASSERT( 0 == myvcs_init( root ) );
	myvcs_repo* r = repo_open( root, lss_false ); mv_log lg; log_load( r, &lg );
	T_ASSERT( 3 == lg.count );												/// baseline 2 + c0
	T_ASSERT( MV_EV_BASELINE == lg.entries[ 0 ].snap.event );
	T_ASSERT( MV_ENTRY_COMMIT == lg.entries[ 2 ].kind && 0 == lg.entries[ 2 ].commit.id );
	mv_change* ch; lss_u32 n; log_pending( &lg, &ch, &n ); T_ASSERT( 0 == n );
	log_free( &lg ); repo_close( r );
}

static void test_myvcs_init_empty_dir( void )
{
	lss_str root = t_tmpdir( );
	T_ASSERT( 0 == myvcs_init( root ) );
	myvcs_repo* r = repo_open( root, lss_false ); mv_log lg; log_load( r, &lg );
	T_ASSERT( 1 == lg.count && MV_ENTRY_COMMIT == lg.entries[ 0 ].kind );
	log_free( &lg ); repo_close( r );
}

static void test_rescan_detects_offline_changes( void )
{
	lss_str root = t_tmpdir( );
	t_write( t_join( root, "a.c" ), "a" ); t_write( t_join( root, "b.c" ), "b" );
	myvcs_init( root );
	t_write( t_join( root, "a.c" ), "a2" ); unlink( t_join( root, "b.c" ) );
	t_write( t_join( root, "c.c" ), "c" );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	T_ASSERT( 3 == snapshot_rescan( r, ig, lss_false, lss_null, lss_null ) );
	T_ASSERT( 0 == snapshot_rescan( r, ig, lss_false, lss_null, lss_null ) );	/// 두 번째는 변화 없음
	ignore_free( ig ); repo_close( r );
}
```

- [ ] **Step 2: 실패 확인**
  - Run: `./tests/unit snapshot`
  - Expected: 링크 오류

- [ ] **Step 3: `snapshot.c` 구현**
  - 크기 검사는 `lstat`의 `st_size > repo_max_file_bytes`로 한다.
  - 정규 파일(`S_ISREG`)만 다룬다.

- [ ] **Step 4: 통과 확인**
  - Run: `./tests/unit snapshot`
  - Expected: `6 tests, 0 failed`

- [ ] **Step 5: Commit** — `git commit -m "feat(core): snapshot, rescan and init with baseline c0"`

---

### Task 7: 줄 단위 diff (`diff.c`)

**Files:**
- Create: `myvcs/core/diff.c`
- Test: `myvcs/tests/test_diff.c` (`suite_diff`)

**Interfaces:**
- Produces
  - `diff_is_binary`: 앞 8000바이트 안에 `\0`이 있으면 `lss_true`
  - `diff_buffers`
    - binary면 `out->binary = lss_true`, `count = 0`
    - 아니면 줄 단위 LCS 결과를 낸다. `text`는 입력 버퍼를 가리키고 줄 끝 `\n`은 제외한다.
    - 같은 위치에서 삭제(`-`)를 추가(`+`)보다 먼저 출력한다.
  - `diff_free`

- [ ] **Step 1: 실패하는 테스트 작성**

```c
static lss_str render( const mv_diff* d )			/// "op+text\n" 이어붙인 문자열 (테스트 헬퍼)
{ ... }

static void test_diff_basic( void )
{
	mv_diff d; lss_cstr a = "a\nb\nc\n", b = "a\nB\nc\nd\n";
	T_ASSERT( 0 == diff_buffers( a, strlen( a ), b, strlen( b ), &d ) );
	T_ASSERT_STR( " a\n-b\n+B\n c\n+d\n", render( &d ) );
	diff_free( &d );
}

static void test_diff_no_trailing_newline( void )
{
	mv_diff d; lss_cstr a = "x\ny", b = "x\ny\n";
	diff_buffers( a, strlen( a ), b, strlen( b ), &d );
	T_ASSERT_STR( " x\n y\n", render( &d ) );
	diff_free( &d );
}

static void test_diff_empty_sides( void )
{
	mv_diff d; lss_cstr b = "1\n2\n";
	diff_buffers( "", 0, b, strlen( b ), &d );
	T_ASSERT_STR( "+1\n+2\n", render( &d ) ); diff_free( &d );
	diff_buffers( b, strlen( b ), "", 0, &d );
	T_ASSERT_STR( "-1\n-2\n", render( &d ) ); diff_free( &d );
}

static void test_diff_binary( void )
{
	mv_diff d; lss_i8 bin[ 4 ] = { 'P', 0, 'K', 3 };
	T_ASSERT( 0 == diff_buffers( "text\n", 5, bin, 4, &d ) );
	T_ASSERT( lss_true == d.binary && 0 == d.count );
	diff_free( &d );
}
```

- [ ] **Step 2: 실패 확인**
  - Run: `./tests/unit diff`
  - Expected: 링크 오류

- [ ] **Step 3: `diff.c` 구현**
  - 앞뒤 공통 줄을 먼저 잘라 낸다.
  - 남은 구간에 O(n·m) LCS 테이블을 만든다.
  - 남은 구간의 n·m이 4,000,000을 넘으면 LCS 대신 "전부 삭제 + 전부 추가"로 대체한다. 메모리를 보호하기 위해서다.
  - 줄 끝 `\n` 차이(마지막 줄)는 무시한다.

- [ ] **Step 4: 통과 확인**
  - Run: `./tests/unit diff`
  - Expected: `4 tests, 0 failed`

- [ ] **Step 5: Commit** — `git commit -m "feat(core): line diff"`

---

### Task 8: 파일 단위 복원 (`restore.c`)

**Files:**
- Create: `myvcs/core/restore.c`
- Test: `myvcs/tests/test_restore.c` (`suite_restore`)

**Interfaces:**
- Consumes: `snapshot_path`, `log_load`, `log_find_snapshot`, `log_state_seq`, `store_write_to`, `log_append_snapshot`
- Produces: `restore_file( repo, ig, path, from_seq, out_backup_seq )`
  1. `from_seq`가 `path`의 스냅샷이 아니면 -1, `errno = EINVAL`. rename 스냅샷은 새 경로를 기준으로 본다.
  2. `snapshot_path( path )`로 현재 디스크 상태를 먼저 기록한다. 그 뒤 `log_state_seq( path )`를 `*out_backup_seq`에 넣는다.
  3. 대상 해시가 `"-"`면 파일을 `unlink`한다. 아니면 `store_write_to`로 쓴다.
  4. `log_append_snapshot( MV_EV_RESTORE, path, "<from_seq>", hash )`. 대상 해시가 현재와 같으면 3~4를 건너뛰고 0을 반환한다.
  - 반환: 0 성공, -1 실패
  - 실행 취소는 `restore_file( repo, ig, path, backup_seq, lss_null )`이다.

- [ ] **Step 1: 실패하는 테스트 작성**

```c
static void test_restore_and_undo( void )
{
	lss_str root = t_tmpdir( ); t_write( t_join( root, "a.txt" ), "v1" );
	myvcs_init( root );													/// seq1 baseline v1, seq2 c0
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	t_write( t_join( root, "a.txt" ), "v2" );							/// 아직 스냅샷 없음
	lss_u32 backup = 0;
	T_ASSERT( 0 == restore_file( r, ig, "a.txt", 1, &backup ) );
	T_ASSERT_STR( "v1", t_read( t_join( root, "a.txt" ) ) );
	T_ASSERT( 3 == backup );											/// v2 가 먼저 기록됨
	T_ASSERT( 0 == restore_file( r, ig, "a.txt", backup, lss_null ) );	/// 실행 취소
	T_ASSERT_STR( "v2", t_read( t_join( root, "a.txt" ) ) );
	mv_snapshot s;
	T_ASSERT( 0 == snapshot_path( r, ig, "a.txt", lss_false, &s ) );		/// 자기 쓰기 = 변화 없음
	ignore_free( ig ); repo_close( r );
}

static void test_restore_into_deleted_dir( void )
{
	lss_str root = t_tmpdir( ); t_write( t_join( root, "d/e/f.txt" ), "keep" );
	myvcs_init( root );
	unlink( t_join( root, "d/e/f.txt" ) ); rmdir( t_join( root, "d/e" ) ); rmdir( t_join( root, "d" ) );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	lss_u32 backup;
	T_ASSERT( 0 == restore_file( r, ig, "d/e/f.txt", 1, &backup ) );
	T_ASSERT_STR( "keep", t_read( t_join( root, "d/e/f.txt" ) ) );
	T_ASSERT( 0 == restore_file( r, ig, "d/e/f.txt", backup, lss_null ) );	/// 실행 취소 = 다시 삭제
	T_ASSERT( 0 != access( t_join( root, "d/e/f.txt" ), F_OK ) );
	ignore_free( ig ); repo_close( r );
}

static void test_restore_wrong_path_rejected( void )
{
	lss_str root = t_tmpdir( ); t_write( t_join( root, "a" ), "1" ); t_write( t_join( root, "b" ), "2" );
	myvcs_init( root );
	myvcs_repo* r = repo_open( root, lss_true ); mv_ignore* ig = ignore_new( root );
	lss_u32 backup;
	T_ASSERT( -1 == restore_file( r, ig, "b", 1, &backup ) && EINVAL == errno );	/// seq1 은 "a"
	ignore_free( ig ); repo_close( r );
}
```

- [ ] **Step 2: 실패 확인**
  - Run: `./tests/unit restore`
  - Expected: 링크 오류

- [ ] **Step 3: `restore.c` 구현** (계약은 Interfaces 1~4단계)

- [ ] **Step 4: 통과 확인**
  - Run: `./tests/unit restore`
  - Expected: `3 tests, 0 failed`

- [ ] **Step 5: Commit** — `git commit -m "feat(core): per-file restore with undo backup"`

---

### Task 9: inotify 감시 (`watch.c`)

**Files:**
- Create: `myvcs/core/watch.c`
- Test: `myvcs/tests/test_watch.c` (`suite_watch`)

**Interfaces:**
- Consumes: `snapshot_path`, `snapshot_rescan`, `ignore_*`, `repo_*`, `log_append_snapshot`, `store_put`, `log_state_foreach`
- Produces
  - `mv_now_ms`: `CLOCK_MONOTONIC` 밀리초
  - `watch_start`
    - 내부에서 `ignore_new( repo_root )`를 만든다.
    - `snapshot_rescan( baseline = lss_false, cb->on_snapshot )`로 시작 스캔을 한다.
    - `inotify_init1( IN_NONBLOCK | IN_CLOEXEC )`, 루트부터 재귀로 `inotify_add_watch`
    - 마스크: `IN_CLOSE_WRITE | IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_ATTRIB`, 무시 대상 디렉토리는 건너뜀
    - `inotify_add_watch`가 `ENOSPC`면 `cb->on_error( "감시할 수 있는 폴더 수를 넘었어요: <경로>" )` 후 계속한다.
  - `watch_handle_events`: 읽을 수 있는 이벤트를 모두 읽어 처리한다. 반환값은 처리한 이벤트 수다.
  - `watch_timeout_ms`: 대기 중인 경로가 없으면 -1, 있으면 가장 이른 마감까지 남은 ms(최소 0)
  - `watch_flush`: 마감이 지난 경로에 `snapshot_path`를 실행한다. 결과가 1이면 `on_snapshot`을 호출한다. 반환값은 만든 스냅샷 수다.
  - `watch_dir_count`, `watch_stop`
- 이벤트 처리 규칙
  - 이름이 무시 대상이면 버린다.
  - 파일 이벤트(CLOSE_WRITE, CREATE, DELETE, ATTRIB): 그 경로를 대기 목록에 넣고 마감을 `now + debounce_ms`로 갱신한다.
  - `IN_CREATE | IN_ISDIR` 또는 `IN_MOVED_TO | IN_ISDIR`: 그 디렉토리를 재귀로 watch에 추가하고, 안의 파일을 전부 대기 목록에 넣는다.
  - `IN_DELETE | IN_ISDIR`, `IN_MOVED_FROM | IN_ISDIR`: `log_state_foreach( prefix )`로 그 아래 추적 경로를 전부 대기 목록에 넣는다.
  - 파일 `IN_MOVED_FROM`: cookie와 경로를 기억하고, 경로도 대기 목록에 넣는다.
  - 파일 `IN_MOVED_TO`
    - 같은 cookie의 FROM이 있고 양쪽 모두 무시 대상이 아니며 FROM 경로가 추적 중이면: 즉시 `store_put` + `log_append_snapshot( MV_EV_RENAME, to, from, hash )`. 두 경로를 대기 목록에서 빼고 `on_snapshot`을 호출한다.
    - 그 외에는 TO 경로를 대기 목록에 넣는다.
    - vim 방식은 TO가 `file~`라 무시 대상이므로, FROM 경로가 대기 목록에 남는다. 그 뒤 새 파일이 생기면 MODIFY 하나로 정리된다.
  - `IN_Q_OVERFLOW`: `snapshot_rescan`을 한 번 실행한다.
  - `IN_IGNORED`: `wd` 테이블에서 제거한다.
- 자료구조: `wd → 상대 경로`는 `GHashTable( int → char* )`, 대기 목록은 `GHashTable( 경로 → 마감 ms )`, cookie 표는 작은 배열(최근 16개)

- [ ] **Step 1: 실패하는 테스트 작성**

```c
typedef struct { lss_u32 n; mv_event last; } t_seen;
static void on_snap( const mv_snapshot* s, lss_ptr ud ) { t_seen* t = ud; t->n++; t->last = s->event; }

static void pump( mv_watcher* w, lss_i32 ms )			/// ms 동안 poll + handle + flush
{
	lss_i64 end = mv_now_ms( ) + ms;
	while( mv_now_ms( ) < end )
	{
		struct pollfd p = { watch_fd( w ), POLLIN, 0 };
		lss_i32 to = watch_timeout_ms( w, mv_now_ms( ) );
		poll( &p, 1, ( -1 == to || to > 50 ) ? 50 : to );
		watch_handle_events( w, mv_now_ms( ) );
		watch_flush( w, mv_now_ms( ) );
	}
}

static mv_watcher* setup( lss_str* root, myvcs_repo** r, t_seen* seen )
{
	*root = t_tmpdir( ); myvcs_init( *root );
	*r = repo_open( *root, lss_true );
	static mv_callbacks cb; cb.on_snapshot = on_snap; cb.on_error = lss_null; cb.ud = seen;
	return watch_start( *r, &cb );
}

static void test_watch_debounce_single_snapshot( void )
{
	lss_str root; myvcs_repo* r; t_seen s = { 0 };
	mv_watcher* w = setup( &root, &r, &s );
	for( lss_i32 i = 0; i < 5; i++ ) t_write( t_join( root, "a.txt" ), i % 2 ? "x" : "y" );
	pump( w, 700 );
	T_ASSERT( 1 == s.n && MV_EV_CREATE == s.last );
	watch_stop( w ); repo_close( r );
}

static void test_watch_new_subdir_is_watched( void )
{
	lss_str root; myvcs_repo* r; t_seen s = { 0 };
	mv_watcher* w = setup( &root, &r, &s );
	mkdir( t_join( root, "sub" ), 0755 ); pump( w, 100 );
	t_write( t_join( root, "sub/deep.c" ), "1" ); pump( w, 600 );
	T_ASSERT( 1 == s.n );
	T_ASSERT( 2 == watch_dir_count( w ) );
	watch_stop( w ); repo_close( r );
}

static void test_watch_rename_pairs( void )
{
	lss_str root; myvcs_repo* r; t_seen s = { 0 };
	mv_watcher* w = setup( &root, &r, &s );
	t_write( t_join( root, "old.c" ), "body" ); pump( w, 600 ); s.n = 0;
	rename( t_join( root, "old.c" ), t_join( root, "new.c" ) ); pump( w, 600 );
	T_ASSERT( 1 == s.n && MV_EV_RENAME == s.last );
	T_ASSERT( lss_null == log_state_hash( r, "old.c" ) );
	watch_stop( w ); repo_close( r );
}

static void test_watch_vim_style_save( void )
{
	lss_str root; myvcs_repo* r; t_seen s = { 0 };
	mv_watcher* w = setup( &root, &r, &s );
	t_write( t_join( root, "f.c" ), "v1" ); pump( w, 600 ); s.n = 0;
	t_write( t_join( root, "4913" ), "" ); unlink( t_join( root, "4913" ) );
	rename( t_join( root, "f.c" ), t_join( root, "f.c~" ) );
	t_write( t_join( root, "f.c" ), "v2" );
	unlink( t_join( root, "f.c~" ) );
	pump( w, 700 );
	T_ASSERT( 1 == s.n && MV_EV_MODIFY == s.last );
	watch_stop( w ); repo_close( r );
}

static void test_watch_subdir_delete_records_files( void )
{
	lss_str root; myvcs_repo* r; t_seen s = { 0 };
	mv_watcher* w = setup( &root, &r, &s );
	t_write( t_join( root, "d/a" ), "1" ); t_write( t_join( root, "d/b" ), "2" ); pump( w, 600 ); s.n = 0;
	unlink( t_join( root, "d/a" ) ); unlink( t_join( root, "d/b" ) ); rmdir( t_join( root, "d" ) );
	pump( w, 700 );
	T_ASSERT( 2 == s.n && MV_EV_DELETE == s.last );
	watch_stop( w ); repo_close( r );
}

static void test_watch_ignores_repo_dir( void )
{
	lss_str root; myvcs_repo* r; t_seen s = { 0 };
	mv_watcher* w = setup( &root, &r, &s );
	t_write( t_join( root, ".a.swp" ), "x" ); pump( w, 600 );
	T_ASSERT( 0 == s.n );
	watch_stop( w ); repo_close( r );
}
```

- [ ] **Step 2: 실패 확인**
  - Run: `./tests/unit watch`
  - Expected: 링크 오류

- [ ] **Step 3: `watch.c` 구현**
  - 규칙은 위 Interfaces를 따른다.
  - `read()` 버퍼는 `__attribute__(( aligned( __alignof__( struct inotify_event ) ) ))`로 `PAGESIZE`를 잡는다.
  - 가변 길이 이벤트 순회는 src7과 같은 방식으로 한다.

- [ ] **Step 4: 통과 확인**
  - Run: `./tests/unit watch`
  - Expected: `6 tests, 0 failed` (리눅스 파일 시스템에서 실행)

- [ ] **Step 5: 전체 단위 테스트**
  - Run: `./tests/unit`
  - Expected: `37 tests, 0 failed`

- [ ] **Step 6: Commit** — `git commit -m "feat(core): recursive inotify watcher with debounce and rename pairing"`

---

### Task 10: CLI (`cli/main.c`)와 통합 시나리오

**Files:**
- Create: `myvcs/cli/main.c`, `myvcs/tests/cli_test.sh`

**Interfaces:**
- Consumes: myvcs.h 전체
- Produces: 실행 파일 `myvcs`. 저장소는 현재 디렉토리부터 `repo_find_root`로 찾는다. 성공 시 exit 0, 실패 시 1.

| 명령 | 잠금 | 동작과 출력 |
|---|---|---|
| `myvcs init [dir]` | — | `myvcs_init`. 출력 `저장소를 만들었어요: <절대경로> (파일 N개, c0)`. 이미 있으면 `이미 저장소가 있어요` |
| `myvcs watch` | 쓰기 | `repo_on_remote_fs`면 `경고: 이 폴더는 Windows 드라이브라 변경을 감지하지 못할 수 있어요`. `watch_start` 후 `poll()` 루프. 스냅샷마다 `#<seq> <event> <path>`. SIGINT/SIGTERM(`sigaction`)이면 `감시를 멈췄어요` 후 종료 |
| `myvcs status` | 읽기 | `log_pending`. 줄마다 `<A/M/D/R> <path> (<n>)`, R은 `R <old> -> <new> (<n>)`. 없으면 `변경사항이 모두 커밋됐어요` |
| `myvcs log` | 읽기 | 최신순. 커밋은 `c<id>  <YYYY-MM-DD HH:MM>  <message>`, 스냅샷은 `  #<seq> <event> <path> <hash 7자>` |
| `myvcs commit -m <msg>` | 쓰기 | 빈 메시지면 `커밋 메시지를 입력해 주세요`. pending 없으면 `커밋할 변경사항이 없어요`. 성공 시 `커밋했어요: c<id> (스냅샷 N개)` |
| `myvcs show c<id>` | 읽기 | `log_commit_changes` 결과를 status와 같은 형식으로 출력 |
| `myvcs diff <seq>` | 읽기 | 그 스냅샷과 `log_prev_hash`(직전 버전)의 diff. 줄마다 `op` + text. binary면 `바이너리 파일이라 미리볼 수 없어요` |
| `myvcs diff <path>` | 읽기 | 마지막 커밋 시점(`log_pending`의 base_hash) 대비 현재 디스크 |
| `myvcs restore <path> <seq>` | 쓰기 | `restore_file`. 출력 `복원했어요. 되돌리려면: myvcs restore <path> <backup_seq>` |

- 쓰기 명령은 잠금 실패 시 `다른 myvcs가 이 저장소를 쓰고 있어요`를 출력하고 exit 1.

- [ ] **Step 1: 실패하는 통합 스크립트 작성** (`tests/cli_test.sh`, `set -euo pipefail`)
  - 시나리오와 기대값(실패 시 원인 출력 후 exit 1)
    1. 임시 디렉토리에 `a.c`(`v1`)를 만들고 `myvcs init` → 출력에 `c0` 포함
    2. `myvcs watch &` 실행, 0.5초 대기 → `printf v2 > a.c`, `mkdir sub && echo x > sub/b.c` → 1초 대기
    3. `myvcs status` 출력에 `M a.c`와 `A sub/b.c` 포함
    4. watch가 살아 있는 동안 `myvcs commit -m t` → exit 1, 출력에 `다른 myvcs가` 포함
    5. `kill -INT` 후 `wait` → `myvcs commit -m "두 번째"` → `커밋했어요: c1`
    6. `myvcs status` → `변경사항이 모두 커밋됐어요`
    7. `myvcs restore a.c 1` → `cat a.c`가 `v1`. 출력의 backup seq로 `myvcs restore a.c <backup>` → `cat a.c`가 `v2`
    8. `myvcs diff 1`이 exit 0 (`+v1` 포함), `myvcs log` 출력에 `c1`로 시작하는 줄과 `c0`으로 시작하는 줄이 있고, `c1` 줄이 `c0` 줄보다 위에 있음

- [ ] **Step 2: 실패 확인**
  - Run: `make myvcs && bash tests/cli_test.sh`
  - Expected: `myvcs` 미빌드 또는 첫 검증 실패

- [ ] **Step 3: `cli/main.c` 구현**
  - 명령 표대로 구현한다.
  - watch 루프: `poll( fd, watch_timeout_ms )` → `watch_handle_events` → `watch_flush`
  - 시그널 핸들러는 `volatile sig_atomic_t` 플래그만 세운다. `poll`이 `EINTR`로 돌아오면 루프를 빠져나간다.

- [ ] **Step 4: 통과 확인**
  - Run: `make check`
  - Expected: `37 tests, 0 failed`, `cli_test: OK`

- [ ] **Step 5: Commit** — `git commit -m "feat(cli): myvcs command line with integration test"`

---

## 다음 계획

**계획 2: GTK4 GUI**는 이 계획이 끝난 뒤(또는 Task 1의 `myvcs.h` 확정 직후 가짜 데이터로 병행) 작성한다. 다룰 범위는 이렇다.
- 메인 창, 헤더바, 배너, 요약 카드, 타임라인, diff 뷰, 커밋 다이얼로그, 토스트, 시작 화면, 변경사항 탭
- 코어를 `g_unix_fd_add`와 `g_timeout_add`로 연결
