# myvcs

**저장할 때마다 자동으로 기록되는 작은 버전 관리 도구.**
파일을 저장하면 inotify로 바로 감지해 스냅샷을 남기고, 원할 때 묶어서 커밋한다.
과거 버전을 보고, 비교하고, 되돌릴 수 있다. 되돌린 것도 실행 취소할 수 있다.

C11 코어 + 명령행 도구(`myvcs`) + GTK4/libadwaita 화면(`myvcs-gui`)으로 되어 있다.

![타임라인과 diff](docs/images/timeline.png)

| 변경사항 탭 | 다크 모드 · 커밋 안 파일 목록 |
|---|---|
| ![변경사항 탭](docs/images/changes.png) | ![다크 모드](docs/images/dark.png) |

## 기능

- **실시간 기록** — 저장 한 번에 점 하나. 에디터가 임시 파일을 만들었다가 이름을 바꿔 저장해도(gedit, VS Code, `sed -i`) 한 번으로 센다. 내용이 같으면 기록하지 않는다.
- **커밋** — 쌓인 스냅샷을 메시지 하나로 묶는다. 타임라인에서는 커밋 아래로 접힌다.
- **diff** — 스냅샷마다 직전 버전과 비교, 커밋은 파일별로, `현재와 비교`로 지금 파일과 비교. 줄 번호, 같은 줄 접기, 다크 모드 색.
- **복원과 실행 취소** — 확인 창을 거쳐 복원하고, 10초 동안 `실행 취소`로 되돌릴 수 있다. 복원 직전 내용도 기록해 둔다.
- **변경사항 탭** — 마지막 커밋 이후 바뀐 파일을 파일당 한 줄로. `마지막 커밋으로 되돌리기`.
- **앱이 꺼진 동안의 변경** — 다시 열 때 찾아서 한 묶음으로 보여 준다.

## 빌드

Ubuntu 24.04 (WSL 포함) 기준.

```bash
sudo apt install build-essential pkg-config libglib2.0-dev libgtk-4-dev libadwaita-1-dev fonts-noto-cjk
cd myvcs
make            # myvcs (CLI) + myvcs-gui (libadwaita 1.5 이상이 있으면)
make gui        # GUI만
make check      # 단위 테스트 + CLI 통합 시나리오
```

`fonts-noto-cjk`가 없으면 화면의 한글이 네모로 보인다.

## 사용법

### 화면

```bash
./myvcs-gui              # 시작 화면에서 폴더 선택
./myvcs-gui ~/project    # 바로 열기
```

처음 고른 폴더는 `시작하기`를 누르면 저장소(`.myvcs/`)를 만든다.

| 단축키 | 동작 |
|---|---|
| `Ctrl+Enter` | 커밋하기 |
| `Ctrl+1` / `2` / `3` | 타임라인 / 커밋 / 변경사항 탭 |
| `Ctrl+O` | 다른 폴더 열기 |
| `Ctrl+?` | 단축키 창 |

### 명령행

```bash
myvcs init [dir]            # 저장소 만들기
myvcs watch                 # 변경 감시 (Ctrl+C 로 종료)
myvcs status                # 커밋되지 않은 변경
myvcs log                   # 기록 (최신순)
myvcs commit -m "메시지"    # 커밋
myvcs show c1               # 커밋의 변경
myvcs diff <seq|경로>       # 변경 내용
myvcs restore <경로> <seq>  # 그 시점으로 복원
```

한 저장소는 한 번에 하나의 `myvcs`(watch 또는 GUI)만 쓸 수 있다. 다른 쪽이 쓰고 있으면 `다른 myvcs가 이 저장소를 쓰고 있어요`가 뜬다.

## WSL 주의사항

- 저장소는 **리눅스 쪽 홈(`~/`) 아래**에 둔다. Windows 드라이브(`/mnt/c/...`)에서는 inotify가 Windows 쪽 변경을 받지 못한다. 그런 폴더를 열면 앱이 경고 배너를 띄운다.
- 화면은 WSLg로 뜬다 (Windows 11 기본).

## 저장 형식

```
.myvcs/
  log          한 줄에 기록 하나 (탭 구분): S(스냅샷)/C(커밋), 순번, 시각, 사건, 경로, 해시
  objects/     파일 내용. 해시 이름으로 한 번만 저장
```

`cat .myvcs/log`로 그대로 읽을 수 있다.

## 시연

`docs/demo-checklist.md`를 따라 한다. 예제 폴더는 `bash myvcs/tests/demo_setup.sh`로 만든다.

## 문서

- 설계: `docs/superpowers/specs/2026-11-24-myvcs-design.md`
- 구현 계획: `docs/superpowers/plans/`
