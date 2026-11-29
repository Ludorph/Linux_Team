#ifndef __REPO_INTERNAL_H__
#define __REPO_INTERNAL_H__

#include <glib.h>
#include "myvcs.h"

/// state 테이블의 값. 경로별 마지막 해시와 seq
struct mv_state
{
	lss_i8		hash[ 41 ];
	lss_u32		seq;
};

struct myvcs_repo
{
	lss_str			root;
	lss_str			dot_dir;
	lss_i32			lock_fd;				/// -1 이면 읽기 전용
	lss_u32			debounce_ms;
	lss_u64			max_file_bytes;
	lss_u32			next_seq;
	lss_u32			next_commit_id;
	lss_u32			last_commit_last_seq;
	GHashTable*		state;					/// 키: 경로( g_strdup ), 값: struct mv_state*
};

/// log.c - repo_open 이 호출. log 를 읽어 state 와 카운터를 다시 만든다
extern lss_i32		log_rebuild_state( myvcs_repo* repo );

#endif	/// #ifndef __REPO_INTERNAL_H__
