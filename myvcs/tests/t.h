#ifndef __T_H__
#define __T_H__

#include <stdio.h>
#include <string.h>
#include "../core/myvcs.h"

extern int t_fail;
extern int t_total;

/// 조건이 거짓이면 파일:줄: 조건식을 stderr 에 출력하고 현재 테스트 함수에서 return
#define T_ASSERT( cond ) \
	do { \
		if( !( cond ) ) \
		{ \
			fprintf( stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond ); \
			t_fail++; \
			return; \
		} \
	} while( 0 )

#define T_ASSERT_STR( a, b ) \
	do { \
		const char* t_a_ = ( a ); \
		const char* t_b_ = ( b ); \
		if( lss_null == t_a_ || lss_null == t_b_ || 0 != strcmp( t_a_, t_b_ ) ) \
		{ \
			fprintf( stderr, "%s:%d: %s == %s ( \"%s\" vs \"%s\" )\n", __FILE__, __LINE__, #a, #b, \
				t_a_ ? t_a_ : "(null)", t_b_ ? t_b_ : "(null)" ); \
			t_fail++; \
			return; \
		} \
	} while( 0 )

/// 테스트 함수 하나 실행. 실패 여부와 상관없이 t_total 증가
#define T_RUN( fn ) \
	do { \
		t_total++; \
		fn(); \
	} while( 0 )

/// mkdtemp( "/tmp/mvtest-XXXXXX" ). 호출자가 free
extern lss_str	t_tmpdir( void );
/// 부모 디렉토리를 자동 생성하고 text 를 path 에 쓴다
extern void		t_write( lss_cstr path, lss_cstr text );
/// 파일 전체를 읽어 malloc 한 문자열로 반환. 실패하면 lss_null
extern lss_str	t_read( lss_cstr path );
/// "a/b" 를 malloc 해서 반환
extern lss_str	t_join( lss_cstr a, lss_cstr b );

#endif	/// #ifndef __T_H__
