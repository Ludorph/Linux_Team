#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "repo_internal.h"

/// snapshot_path 가 기록하지 않고 넘어간 경로를 덮어쓰지 않도록 막는다.
/// 무시 대상(EPERM), 일반 파일이 아님(디렉토리 EISDIR, 그 밖 EPERM), max_file_mb 초과(EFBIG)면 -1.
/// 경로가 없으면 0 (복원해도 잃을 내용이 없다)
static lss_i32 restore_guard( const myvcs_repo* repo, const mv_ignore* ig, lss_cstr path, lss_cstr apath )
{
	struct stat st;

	if( lss_null != ig && lss_true == ignore_match( ig, path ) )
	{
		errno = EPERM;
		return -1;
	}
	if( -1 == lstat( apath, &st ) )
		return ( ENOENT == errno || ENOTDIR == errno ) ? 0 : -1;
	if( S_ISDIR( st.st_mode ) )
	{
		errno = EISDIR;
		return -1;
	}
	if( !S_ISREG( st.st_mode ) )
	{
		errno = EPERM;								/// 심볼릭 링크, 장치 파일 등
		return -1;
	}
	if( (lss_u64)st.st_size > repo_max_file_bytes( repo ) )
	{
		errno = EFBIG;
		return -1;
	}
	return 0;
}

lss_i32 restore_file( myvcs_repo* repo, const mv_ignore* ig, lss_cstr path, lss_u32 from_seq, lss_u32* out_backup_seq )
{
	mv_log				log;
	const mv_snapshot*	target;
	char				hash[ MV_HASH_LEN + 1 ];	/// 복원할 해시. 삭제면 "-"
	char				apath[ PATH_MAX ];
	char				aux[ 16 ];
	lss_cstr			cur;
	lss_i32				backup;
	lss_i32				ret;

	do
	{
		if( lss_null != repo && lss_null != path && '\0' != path[ 0 ] && 0 <= repo->lock_fd )
			break;
		errno = ( lss_null != repo && repo->lock_fd < 0 ) ? EROFS : EINVAL;
		return -1;
	} while( lss_false );

	/// 1. from_seq 가 path 의 스냅샷인지 확인하고 대상 해시를 복사해 둔다
	if( -1 == log_load( repo, &log ) )
		return -1;
	target = log_find_snapshot( &log, from_seq );
	if( lss_null == target || 0 != strcmp( target->path, path ) )
	{
		log_free( &log );
		errno = EINVAL;
		return -1;
	}
	snprintf( hash, sizeof hash, "%s", target->hash );
	log_free( &log );

	if( -1 == repo_abs_path( repo, path, apath, sizeof apath ) )
		return -1;

	/// 2. 현재 디스크 상태를 먼저 기록한다. 이 seq 가 실행 취소용 백업이다
	ret = snapshot_path( repo, ig, path, lss_false, lss_null );
	if( -1 == ret )
		return -1;
	/// 기록하지 않았다면(0) 디스크 내용이 state 와 같다는 보장이 없다. 되돌릴 수 없는 덮어쓰기는 거부한다
	if( 0 == ret && -1 == restore_guard( repo, ig, path, apath ) )
		return -1;
	backup = log_state_seq( repo, path );
	if( -1 == backup )
	{
		/// 추적에서 빠진 경로(예: 이름이 바뀌어 사라짐). 디스크에 없으므로 삭제 스냅샷을 백업으로 남긴다
		backup = log_append_snapshot( repo, MV_EV_DELETE, path, lss_null, "-" );
		if( -1 == backup )
			return -1;
	}

	/// 3. 대상이 현재와 같으면 할 일이 없다
	cur = log_state_hash( repo, path );				/// lss_null 이면 없음
	if( lss_null == cur ? 0 == strcmp( hash, "-" ) : 0 == strcmp( hash, cur ) )
	{
		if( lss_null != out_backup_seq )
			*out_backup_seq = (lss_u32)backup;
		return 0;
	}

	if( 0 == strcmp( hash, "-" ) )
	{
		if( -1 == unlink( apath ) && ENOENT != errno )
			return -1;
	}
	else if( -1 == store_write_to( repo, hash, apath ) )
		return -1;

	/// 4. 복원도 하나의 스냅샷으로 남긴다. state 가 갱신되어 이후 snapshot_path 는 변화 없음으로 본다
	snprintf( aux, sizeof aux, "%u", (unsigned)from_seq );
	if( -1 == log_append_snapshot( repo, MV_EV_RESTORE, path, aux, hash ) )
		return -1;
	if( lss_null != out_backup_seq )
		*out_backup_seq = (lss_u32)backup;
	return 0;
}
