#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "repo_internal.h"

lss_i32 restore_file( myvcs_repo* repo, const mv_ignore* ig, lss_cstr path, lss_u32 from_seq, lss_u32* out_backup_seq )
{
	mv_log				log;
	const mv_snapshot*	target;
	char				hash[ MV_HASH_LEN + 1 ];	/// 복원할 해시. 삭제면 "-"
	char				apath[ PATH_MAX ];
	char				aux[ 16 ];
	lss_cstr			cur;
	lss_i32				backup;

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

	/// 2. 현재 디스크 상태를 먼저 기록한다. 이 seq 가 실행 취소용 백업이다
	if( -1 == snapshot_path( repo, ig, path, lss_false, lss_null ) )
		return -1;
	backup = log_state_seq( repo, path );
	if( -1 == backup )
	{
		errno = EINVAL;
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

	if( -1 == repo_abs_path( repo, path, apath, sizeof apath ) )
		return -1;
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
