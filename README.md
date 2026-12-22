# LyraAgentWingman

언리얼 엔진 5.8의 Lyra 샘플에 AI 동료를 추가하는 플러그인입니다. "거리가 가장 짧은 거점으로 가"처럼 평소 말로 명령하면 동료가 알아듣고 움직입니다.

혼자 만들고 있고 아직 완성 전입니다. 지금은 이동 명령까지 되고, 다음으로 수류탄 투척과 자리 지키기를 만들 예정입니다.

![명령을 받고 거점으로 이동하는 동료](Docs/media/demo.gif)

PC에서 돌린 로컬 LLM(qwen3.5:9b)이 실제로 답한 장면입니다. 답이 오기까지 21초가 걸려서 그 구간만 8배속으로 돌렸습니다. 명령할 때 가장 가까웠던 26m 거리의 거점을 골랐고, 기다리는 동안 동료가 돌아다니는 건 Lyra 기본 AI의 움직임입니다.

[설계와 측정 기록](Docs/Design.md) · [상세 계획](Docs/Roadmap.md) · [변경 이력](CHANGELOG.md) · [설치](#설치)

## 지금 되는 것

- 자연어 명령으로 플레이어나 거점까지 이동
- "따라와", "이리 와"처럼 미리 정해 둔 명령 7개는 LLM을 거치지 않고 바로 실행
- LLM 응답을 파일로 저장해 두고 나중에 LLM 없이 재생
- 응답 시간과 이동 결과를 로그로 기록

명령은 아직 콘솔로 입력하고, 동료의 대답은 화면에 글자로만 나옵니다. 계획에 여러 단계가 들어 있어도 첫 이동만 실행합니다.

## 개발 계획

| 단계 | 내용 | 상태 |
| --- | --- | --- |
| M0 | 플러그인 뼈대, 전용 Experience | 완료 (2026-12-10) |
| M1 | LLM 연결, 응답 검사, 녹화와 재생 | 완료 (2026-12-21) |
| M2 | 명령을 받아 이동하기, 정해 둔 명령 바로 실행 | 완료 (2026-12-22) |
| M3 | 여러 행동 이어서 하기, 수류탄, 자리 지키기 | 다음 작업 |
| M4 | 실패했을 때 다시 요청하고 계획 고치기 | 예정 |
| M5 | 적, 엄폐물, 플레이어 시선 같은 주변 정보 전달 | 예정 |
| M6 | 멀티플레이 | 시간이 되면 진행 |
| M7 | 클라우드 LLM이 응답하지 않을 때 로컬 LLM으로 전환 | 예정 |
| M8 | 명령 입력창과 상태 표시, 응답을 기다리는 동안의 연출 | 예정 |
| M9 | 정해 둔 명령으로 성공률 측정, 문서 정리 | 예정 |

순서와 내용은 만들면서 바뀔 수 있습니다. 단계별 완료 기준은 [상세 계획](Docs/Roadmap.md)에 적어 두었습니다.

## 동작 방식

```mermaid
flowchart LR
  A[명령] --> B{정해 둔 명령인가}
  B -- 예 --> D[행동 계획]
  B -- 아니요 --> C[LLM] --> D
  D --> E[C++ 검사]
  E -- 통과 --> F[이동]
  E -- 실패 --> G[이유 표시]
```

LLM은 무엇을 할지 JSON으로 답하기만 하고, 실행은 C++가 합니다. LLM이 없는 거점을 대거나 형식에 맞지 않는 답을 할 때가 있어서, 실행 전에 행동 이름과 대상을 모두 검사합니다. 다만 실제로 있는 다른 거점을 잘못 고른 경우는 아직 걸러내지 못합니다.

답이 늦게 오는 경우도 처리했습니다. LLM을 기다리는 사이 "따라와"로 동료를 먼저 움직였다면, 뒤늦게 도착한 예전 계획은 버립니다.

Lyra 원본은 수정하지 않았습니다. 동료는 전용 Experience를 골랐을 때만 나오며, 명령 검사와 이동은 서버에서만 실행되게 해서 나중에 멀티플레이를 붙일 수 있게 했습니다.

코드는 `Source/AgentWingmanRuntime/`에 있고, 아래 파일부터 보시면 됩니다.

- [`AIAgentGameStateComponent.cpp`](Source/AgentWingmanRuntime/Private/AIAgentGameStateComponent.cpp): 명령을 받아 처리하는 흐름, 동료 스폰, 내비메시 재빌드
- [`AIAgentActionComponent.cpp`](Source/AgentWingmanRuntime/Private/AIAgentActionComponent.cpp): 이동 실행, 도중에 동료가 죽거나 목표가 사라졌을 때의 처리
- [`AIAgentPlanParser.cpp`](Source/AgentWingmanRuntime/Private/AIAgentPlanParser.cpp): LLM 응답 검사
- [`AIAgentRecording.cpp`](Source/AgentWingmanRuntime/Private/AIAgentRecording.cpp), [`AIAgentReplayProvider.cpp`](Source/AgentWingmanRuntime/Private/AIAgentReplayProvider.cpp): 응답 녹화와 재생

## 만들면서 겪은 문제

**봇이 전혀 움직이지 않았습니다.** 플러그인이 동작하지 않는 Lyra 기본 Experience에서도 마찬가지였습니다. 맵에 저장된 길찾기 데이터(내비메시)를 5.8 에디터가 버리고, 게임 중에는 다시 만들지 못하게 막혀 있는 것이 원인이었습니다. 맵을 다시 저장하면 Lyra 원본이 바뀌기 때문에, Experience가 로드된 뒤 플러그인에서 내비메시를 다시 만들도록 했습니다.

**LLM 응답이 게임 중에 훨씬 느렸습니다.** 게임을 끄고 재도 가장 빠른 모델이 2.44초였고, 게임 중에는 6~24초가 걸렸습니다. 그래서 명령을 받으면 먼저 "라져!"라고 답하고, "따라와"처럼 자주 쓰는 명령은 미리 정해 두고 LLM 없이 처리하도록 바꿨습니다.

![따라와 명령](Docs/media/demo_follow.gif)

"따라와"를 입력한 장면입니다. LLM을 부르지 않아 바로 움직입니다. 플레이어에게 한 번 다가오는 동작이고, 계속 따라다니지는 않습니다. 화면에 뜬 엔진 경고 한 줄은 편집하면서 지웠습니다.

원인을 찾은 과정과 엔진 코드 위치는 [설계와 측정 기록](Docs/Design.md)에 있습니다.

## 테스트와 측정

게임을 실행하지 않고 코드만 확인하는 자동화 테스트를 24개 만들었고, 모두 통과했습니다(2026-12-22). 잘못된 LLM 응답을 거르는지, 없는 대상을 거부하는지, 늦게 온 계획을 버리는지, 저장한 응답이 똑같이 재생되는지 등을 확인합니다. 동료의 실제 이동은 게임을 직접 플레이하며 확인했습니다. 전체 목록은 [설계와 측정 기록](Docs/Design.md#자동화-테스트-24개-agentwingman-필터)에 있습니다.

응답 시간은 Intel Arc A770에서 쟀습니다.

| 상황 | 걸린 시간 | 비고 |
| --- | --- | --- |
| 게임을 끄고 LLM만 실행 | 중앙값 3.54초 | 모델을 미리 띄운 상태, 이동 기능을 넣기 전 요청으로 측정 |
| 게임 실행 중 | 6~24초 | 제한 시간 안에 답이 온 8회, 화면 설정은 통일하지 않음 |
| 정해 둔 명령("따라와") | 약 1.2ms | 이동을 시작할 때까지, 1회 측정 |

게임과 LLM이 GPU를 나눠 써서 플레이 중에는 많이 느립니다. 화면 설정을 낮추지 않았을 때는 120초 제한을 넘겨 실패한 적도 있습니다.

같은 뜻이라도 문장에 따라 결과가 달랐습니다. 게임을 끄고 시험했을 때 가장 가까운 거점을 정확히 고른 횟수는 "가장 가까운 거점으로 가줘"가 10번 중 8번, "거리가 가장 짧은 거점으로 가"가 15번 중 15번이었습니다. 맨 위 영상에는 뒤 문장을 썼습니다.

유료 클라우드 LLM과 리슨 서버에서는 아직 돌려 보지 않았습니다.

## 설치

UE 5.8, Lyra Starter Game, Windows C++ 빌드 환경이 필요합니다. 자연어 명령까지 쓰려면 [Ollama](https://ollama.com/)도 설치해야 합니다.

1. 저장소를 Lyra 프로젝트의 `Plugins/GameFeatures/AgentWingman`에 넣습니다. 폴더 이름은 `AgentWingman`이어야 합니다.
2. `LyraEditor`를 Win64 Development로 빌드합니다. `.uproject`는 건드리지 않아도 됩니다.
3. 에디터에서 전용 Experience를 만듭니다. Lyra 에셋을 복제해야 해서 저장소에는 넣지 않았습니다.
   - ShooterCore의 `Experiences/B_LyraShooterGame_ControlPoints`를 복제해 `AgentWingman Content/Experiences`로 옮기고, 이름을 `B_AgentWingman_ControlPoints`로 바꿉니다. 원본은 저장하지 않습니다.
   - Game Features to Enable에 `AgentWingman`, Action Sets에 `LAS_AgentWingman`을 추가하고 저장합니다.
4. Editor Preferences의 Lyra Developer Settings에서 Experience Override를 `B_AgentWingman_ControlPoints`로 지정합니다. 같은 화면에서 봇 수를 0으로 덮어쓰면 확인하기 편합니다.
5. `L_Convolution_Blockout` 맵을 열고 Standalone으로 PIE를 시작합니다.
6. 콘솔에 `AgentWingman.Command 따라와`를 입력합니다. 여기까지는 LLM이 없어도 됩니다.
7. Ollama 없이 녹화본으로 시험하려면 `AgentWingman.Provider Mock` 뒤 `AgentWingman.Command 안녕?`을 입력합니다.
8. 자연어 명령은 `ollama pull qwen3.5:9b`로 모델을 받은 뒤 입력합니다. 7번을 했다면 먼저 `AgentWingman.Provider Local`로 되돌리고, `AgentWingman.Command 거리가 가장 짧은 거점으로 가`처럼 입력합니다.

`AgentWingman.Debug.ShowTargets`를 입력하면 거점 번호와 거리가 화면에 표시됩니다. 나머지 콘솔 명령은 [설계와 측정 기록](Docs/Design.md#7-콘솔-명령--cvar-및-자동화-테스트-24개)에 정리했습니다. 자동화 테스트는 Session Frontend에서 `AgentWingman`으로 찾아 실행하면 됩니다.

새로 받은 Lyra 프로젝트에 처음부터 설치하는 과정은 아직 확인하지 못했습니다.

## 개발 과정

기획과 설계, 플레이 테스트는 직접 했고, 구현에는 Claude Code를, 소스 분석과 코드 검토에는 Google Antigravity를 활용했습니다.

## 라이선스

코드와 문서의 모든 권리는 저에게 있습니다. 포트폴리오로 공개한 저장소입니다. 언리얼 엔진과 Lyra 파일은 들어 있지 않으며, 각각 [Unreal Engine EULA](https://www.unrealengine.com/eula/unreal)와 [Fab 스탠다드 라이선스](https://www.fab.com/eula)를 따릅니다. Epic Games와는 관계없는 개인 프로젝트입니다.

Unreal® and Unreal Engine® are trademarks or registered trademarks of Epic Games, Inc. in the United States of America and elsewhere.
