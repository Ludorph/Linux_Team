#!/usr/bin/env bash
# 시연용 예제 폴더: 작은 C 프로젝트(파일 4개)를 만든다. 저장소는 만들지 않는다
# (시연 1단계에서 앱으로 폴더를 골라 "시작하기"를 누르는 것부터 보여 주기 위해).
#
# 사용법: bash tests/demo_setup.sh [폴더]   (기본: ~/myvcs-demo)
set -euo pipefail

DIR="${1:-$HOME/myvcs-demo}"

if [ -e "$DIR" ] && [ -n "$(ls -A "$DIR" 2>/dev/null)" ]; then
	echo "이미 내용이 있는 폴더예요: $DIR" >&2
	echo "다른 이름을 주거나 직접 지운 뒤 다시 실행해 주세요." >&2
	exit 1
fi
case "$DIR" in
	/mnt/*) echo "주의: Windows 드라이브(/mnt/...)는 변경 감시가 안 돼요. ~/ 아래를 권해요." >&2 ;;
esac

mkdir -p "$DIR/src"

cat > "$DIR/src/main.c" << 'EOF'
#include <stdio.h>
#include "calc.h"

int main( void )
{
	printf( "2 + 3 = %d\n", add( 2, 3 ) );
	printf( "7 - 4 = %d\n", sub( 7, 4 ) );
	return 0;
}
EOF

cat > "$DIR/src/calc.h" << 'EOF'
#ifndef CALC_H
#define CALC_H

int add( int a, int b );
int sub( int a, int b );

#endif
EOF

cat > "$DIR/src/calc.c" << 'EOF'
#include "calc.h"

int add( int a, int b )
{
	return a + b;
}

int sub( int a, int b )
{
	return a - b;
}
EOF

## Makefile 대신 README: 시연 중에 빌드하면 실행 파일까지 기록돼 타임라인이 지저분해진다
cat > "$DIR/README.md" << 'EOF'
# calc

두 수를 더하고 빼는 작은 예제예요.

    cc -Wall -o calc src/main.c src/calc.c
EOF

echo "시연 폴더를 만들었어요: $DIR"
echo "다음: ./myvcs-gui 를 실행해 이 폴더를 고르고 \"시작하기\"를 누르세요."
