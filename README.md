# LyraAgentWingman

언리얼 엔진 5.8의 Lyra 샘플에 말로 지시하는 AI 동료를 추가하는 플러그인입니다. "적한테 수류탄 던지고 3번 거점으로 가서 지켜"라고 말하면 LLM이 행동 계획을 세우고, C++가 검사한 뒤 차례로 실행합니다.

[결과](#결과) · [주요 코드](#주요-코드) · [구조](#구조) · [되는 것과 안 되는 것](#되는-것과-안-되는-것) · [설치](#설치) · [설계와 측정 기록](Docs/Design.md)

[![목소리로 명령하자 적에게 수류탄을 던지고 3번 거점으로 가서 지키는 동료](Docs/media/m3_command.gif)](https://youtu.be/NyduxRcMyCU)

빨간색이 플레이어, 초록색이 동료입니다. 여러 번 찍어 끝까지 성공한 장면을 골랐고, 중간 일부를 잘라 냈습니다. 찍는 동안 플레이어는 무적, 적은 1명이었습니다.

**[소리가 나는 전체 영상 보기 (유튜브, 2분 4초)](https://youtu.be/NyduxRcMyCU)**

## 만든 이유

- **LLM에 맡길 일과 맡기지 않을 일을 나눠 보고 싶었습니다.** LLM은 사람의 말을 잘 알아듣지만 없는 거점을 대거나 늦게 답하기도 합니다. 그래서 LLM은 계획만 세우고, 검사와 실행은 C++가 합니다.
- **기존 게임을 고치지 않고 붙이는 것이 목표였습니다.** Lyra의 코드와 에셋은 그대로 두고 플러그인만 추가합니다. 동료는 전용 Experience를 골랐을 때만 나옵니다.

| 하는 일 | 담당 |
| --- | --- |
| 말의 뜻을 풀어 행동 순서 정하기 | LLM (자주 쓰는 짧은 명령은 C++ 규칙) |
| 행동과 대상이 올바른지 검사 | C++ |
| 이동, 수류탄 궤적, 사격, 실패 처리 | C++와 Lyra의 GAS·비헤이비어 트리 |
| 목소리를 글로, 대답을 소리로 바꾸기 | 내 PC에서 도는 음성 프로그램 |

## 결과

이동, 수류탄, 지키기, 따라다니기가 섞인 문장 12종을 모델마다 모두 30번 보내 비교했습니다. 지시문과 정답 기준은 같습니다.

| 모델 | 잰 곳 | 응답 시간 중앙값 | 계획이 맞은 횟수 |
| --- | --- | ---: | ---: |
| GPT-6 Luna | 게임 안 | 1.12초 | 30 / 30 |
| Claude Haiku 5.5 | 게임 안 | 1.26초 | 30 / 30 |
| **Gemini 3.5 Flash-Lite (기본값)** | 게임 안 | 1.44초 | 30 / 30 |
| 로컬 qwen3.5:9b (Ollama) | 게임 안 | 4.57초 | 21 / 30 |
| 로컬 qwen3.5:4b (Ollama) | 게임 밖 | 2.23초 | 23 / 30 |
| Qwen3.5-4B (vLLM, Colab 무료 GPU) | 게임 안 | 5.04초 | 27 / 30 |

클라우드 세 모델의 시간 차이는 네트워크에 따라 뒤집힐 수 있는 정도여서, 무료 등급이 있는 Gemini를 기본값으로 정했습니다. 로컬 모델은 거점 번호를 바꿔 답하거나 지키기를 빠뜨리는 일이 있었습니다.

| 그 밖에 확인한 것 | 결과 |
| --- | --- |
| 음성 인식 | 키를 뗀 뒤 글이 나올 때까지 중앙값 1.27초. 명령 10종 중 9종은 3번 모두 맞음 |
| 음성 대답 | 정해 둔 명령을 받은 뒤 0.6~0.9초에 말하기 시작. 동료는 대답을 기다리지 않고 먼저 움직임 |
| 자동화 테스트 | 게임을 실행해 이동·투척·사망·명령 교체를 확인하는 시험을 포함해 156개 통과 |

음성 인식은 조용한 곳에서 녹음한 제 목소리로 쟀고, 시험 문장이 인식기에 준 힌트와 거의 같습니다. 실제로 쓸 때의 정확도로 볼 수는 없습니다. 측정 조건과 나머지 값은 [설계와 측정 기록](Docs/Design.md)에 있습니다.

### 알고 있는 성능 문제와 개선 계획

로컬 LLM은 게임과 GPU를 나눠 쓸 때 크게 느려집니다. LLM을 다른 서버로 옮겨도 무료 GPU(Tesla T4)에서는 5초대였습니다. 지금은 기능을 먼저 만들고, 로컬 LLM을 본격적으로 쓰게 되는 M7에서 개선합니다. 느린 원인을 GPU 경합, GPU 성능, 모델 크기로 나눠 재고 구성을 정할 계획입니다. 순서와 목표는 [상세 계획](Docs/Roadmap.md#llm-서버-성능-측정과-개선-m7)에 있습니다.

## 주요 코드

명령이 처리되는 순서대로 적었습니다. 파일은 모두 `Source/AgentWingmanRuntime/Private/`에 있습니다.

| 순서 | 하는 일 | 파일과 함수 | 볼 점 |
| ---: | --- | --- | --- |
| 1 | 명령 받기 | [`AIAgentGameStateComponent.cpp`](Source/AgentWingmanRuntime/Private/AIAgentGameStateComponent.cpp) `SubmitCommand`, `ExecutePlan`<br>[`AIAgentRules.cpp`](Source/AgentWingmanRuntime/Private/AIAgentRules.cpp) `TryMatch`, `IsSuperseded` | 정해 둔 명령은 LLM 없이 처리하고, 새 명령보다 늦게 온 답은 버림 |
| 2 | LLM 답 검사 | [`AIAgentPlanParser.cpp`](Source/AgentWingmanRuntime/Private/AIAgentPlanParser.cpp) `ParseChatCompletionResponse`, `ValidatePlan`<br>[`AIAgentWorldContext.cpp`](Source/AgentWingmanRuntime/Private/AIAgentWorldContext.cpp) `ValidatePlanForExecution` | 형식, 행동, 대상을 검사하고 하나라도 틀리면 계획 전체를 거절 |
| 3 | 차례로 실행 | [`AIAgentActionComponent.cpp`](Source/AgentWingmanRuntime/Private/AIAgentActionComponent.cpp) `StartPlan`, `StartNextStep`, `FinishStep`<br>[`AIAgentActionQueue.cpp`](Source/AgentWingmanRuntime/Private/AIAgentActionQueue.cpp) | 도중에 동료가 죽거나 목표가 사라지거나 새 명령이 왔을 때의 처리 |
| 4 | 수류탄 | [`AIAgentGrenadeThrow.cpp`](Source/AgentWingmanRuntime/Private/AIAgentGrenadeThrow.cpp) `BuildLaunchCandidates`, `FindThrow`<br>[`GA_AgentGrenade.cpp`](Source/AgentWingmanRuntime/Private/GA_AgentGrenade.cpp) | 궤적을 여러 개 계산해 막히지 않는 것을 고르고, 동료용 GAS 어빌리티로 던짐 |
| 5 | 음성 | [`AIAgentVoiceComponent.cpp`](Source/AgentWingmanRuntime/Private/AIAgentVoiceComponent.cpp) `HandleHeardText`<br>[`AIAgentSpeechComponent.cpp`](Source/AgentWingmanRuntime/Private/AIAgentSpeechComponent.cpp) `Say`, `PlayPart` | 잘못 들은 문장 거르기, 긴 대답을 나눠 먼저 말하기 |

LLM 없이 시험할 수 있게 답을 저장하고 다시 쓰는 코드는 [`AIAgentRecording.cpp`](Source/AgentWingmanRuntime/Private/AIAgentRecording.cpp)와 [`AIAgentReplayProvider.cpp`](Source/AgentWingmanRuntime/Private/AIAgentReplayProvider.cpp)에, 게임을 실행하는 시험은 [`AIAgentPIETests.cpp`](Source/AgentWingmanTests/Private/AIAgentPIETests.cpp)에 있습니다.

## 다른 장면

**따라다니면서 싸우기**: 목소리로 "따라다녀"라고 한 장면입니다. 정해 둔 명령이라 LLM을 부르지 않습니다. 가운데 일부를 잘라 냈습니다.

![따라다니면서 적을 쏘는 동료](Docs/media/m3_follow.gif)

**세 모델에 같은 명령 보내기**: 따로 찍어 나란히 놓았습니다. Gemini는 세 장면 중 가장 빠른 것이고, vLLM은 첫 번째 답이 "지키기"를 빠뜨려 두 번째로 찍은 것입니다. Ollama는 평소보다 두 배쯤 느리게 나왔습니다. 모델 비교는 여러 번 잰 [결과](#결과) 표를 봐 주세요.

![Gemini, vLLM, Ollama에 같은 명령을 보낸 장면](Docs/media/m3_compare.gif)

## 구조

```mermaid
flowchart TD
  V[목소리를 글로, 내 PC] --> B{정해 둔 명령인가}
  T[콘솔 입력] --> B
  B -- 예 --> R[규칙으로 바로 계획]
  B -- 아니요 --> C[LLM이 계획]
  R --> E[C++ 검사]
  C --> E
  E -- 통과 --> F[행동을 차례로 실행]
  E -- 실패 --> G[이유 표시]
```

| 모듈 | 하는 일 |
| --- | --- |
| `AgentWingmanRuntime` | 명령 처리, LLM 연결, 행동 실행, 음성, 화면 표시 |
| `AgentWingmanTests` | 게임을 실행해 동료의 행동을 확인하는 에디터 전용 시험 |

명령 검사와 실행은 서버에서만 합니다. 나중에 멀티플레이를 붙이기 위해서입니다.

### 개발 순서

| 단계 | 내용 | 상태 |
| --- | --- | --- |
| M0 | 플러그인 뼈대, 전용 Experience | 완료 |
| M1 | LLM 연결, 응답 검사, 답 저장과 재생 | 완료 |
| M2 | 명령을 받아 이동하기, 정해 둔 명령 바로 실행 | 완료 |
| M3 | 여러 행동 이어서 하기, 수류탄, 자리 지키기, 따라다니기, 음성 명령과 대답 | 완료 |
| M4 | 실패했을 때 다시 요청하고 계획 고치기, 자기 수류탄 피하기 | 다음 작업 |
| M5 | 적, 엄폐물, 플레이어 시선 같은 주변 정보 전달 | 예정 |
| M6 | 멀티플레이 | 시간이 되면 진행 |
| M7 | 클라우드 LLM이 응답하지 않을 때 로컬 LLM으로 전환, 로컬 LLM 성능 측정과 개선 | 예정 |
| M8 | 명령 입력창, 응답을 기다리는 동안의 연출 | 예정 |
| M9 | 정해 둔 명령으로 성공률 측정, 문서 정리 | 예정 |

혼자 만들고 있고 순서와 내용은 바뀔 수 있습니다. 완료 기준은 [상세 계획](Docs/Roadmap.md)에, 바뀐 내용은 [변경 이력](CHANGELOG.md)에 있습니다.

## 되는 것과 안 되는 것

**됩니다**

- 이동, 수류탄, 자리 지키기, 따라다니기를 한 명령에 최대 5단계까지 이어서 실행
- 이동하거나 따라가는 동안에도 보이는 적을 쏘고, 명령이 없으면 제자리에서 방어
- 수류탄이 닿지 않거나 벽에 막히면 최대 8초 동안 다가가 던질 자리를 찾음
- "따라와", "따라다녀", "1번 거점으로 가", "여기 지켜", "멈춰"는 LLM을 기다리지 않고 바로 실행
- `V`를 누르고 말하면 명령으로 실행하고, 동료가 소리 내어 대답(목소리는 PC 밖으로 보내지 않음)
- 명령이 아닌 말에는 최근 대화를 기억해 짧게 답함
- 동료 머리 위에 지금 하는 일과, 그 행동을 LLM·규칙·저장된 답·게임 AI 중 누가 정했는지 표시
- Gemini, Claude, GPT, Ollama, vLLM을 바꿔 쓰고, 저장해 둔 답으로 LLM 없이 재생

**아직 안 됩니다**

- 실패하면 이유를 알리고 멈출 뿐, 다시 계획하지 않음(M4)
- 던진 수류탄의 위치를 보지 않아, 다음 장소로 가다가 자기 수류탄에 쓰러지는 일이 드물게 있음(M4)
- 실제로 있는 다른 거점을 LLM이 잘못 고르면 걸러 내지 못함
- "저 적을 쏴" 같은 사격 명령이 없음. 수류탄은 적이 6m보다 가까우면 던지지 않음
- "1번 거점"을 2번이나 3번으로 잘못 듣는 일이 있고, 총소리가 섞이면 인식이 크게 떨어짐
- 대답 소리를 만드는 동안 게임이 잠깐 느려짐
- 게임 안 입력창이 없어 글 명령은 콘솔로 입력
- 멀티플레이(리슨 서버)는 확인하지 못함

## 만들면서 겪은 문제

**봇이 전혀 움직이지 않았습니다.** 플러그인이 동작하지 않는 Lyra 기본 Experience에서도 마찬가지였습니다. 맵에 저장된 길찾기 데이터(내비메시)를 5.8 에디터가 버리고, 게임 중에는 다시 만들지 못하게 막혀 있는 것이 원인이었습니다. 맵을 다시 저장하면 Lyra 원본이 바뀌기 때문에, Experience가 로드된 뒤 플러그인에서 내비메시를 다시 만들도록 했습니다.

**Lyra의 수류탄을 AI가 쓸 수 없었습니다.** 원래 수류탄은 플레이어 카메라가 보는 쪽으로 날아갑니다. 동료용 어빌리티를 따로 만들어, 목표에 닿는 궤적을 여러 개 계산하고 벽에 막히지 않는 것을 골라 던지게 했습니다. 너무 가까이 던져 동료가 다치는 것도 시험에서 발견해 최소 거리를 두었습니다.

**로컬 LLM이 게임 중에 훨씬 느렸습니다.** 게임과 LLM이 GPU를 나눠 써서 이동 명령 하나에 6~24초가 걸렸습니다. 그래서 명령을 받으면 먼저 "라져!"라고 답하고, "따라와"처럼 자주 쓰는 명령은 LLM 없이 처리하게 했습니다. 기다리는 동안에는 동료가 제자리에서 싸웁니다.

원인을 찾은 과정과 엔진 코드 위치는 [설계와 측정 기록](Docs/Design.md)에 있습니다.

## 설치

UE 5.8, Lyra Starter Game, Windows C++ 빌드 환경이 필요합니다.

1. 저장소를 Lyra 프로젝트의 `Plugins/GameFeatures/AgentWingman`에 넣고 `LyraEditor`를 빌드합니다.
2. Lyra의 Experience를 복제해 전용 Experience를 만듭니다. Lyra 에셋이라 저장소에는 넣지 않았습니다.
3. PIE를 시작하고 콘솔에 `AgentWingman.Command 따라와`를 입력합니다.

여기까지는 LLM이나 API 키가 없어도 되고, 저장해 둔 답으로 수류탄이 든 명령도 실행해 볼 수 있습니다. 자세한 순서와 LLM, 음성 설정, 문제 해결은 [설치와 설정](Docs/Setup.md)에 있습니다.

새로 받은 Lyra 5.8 프로젝트에 이 순서로 설치해 빌드하고, 두 명령이 실행되는 것까지 확인했습니다(2026-12-29).

## 개발 과정

기획과 설계, 플레이 테스트는 직접 했고, 구현에는 Claude Code를, 소스 분석과 코드 검토에는 Google Antigravity를 활용했습니다.

## 라이선스와 상표

동료의 목소리는 [Supertonic 3](https://huggingface.co/supertone-oss-archive/supertonic-3) 모델(OpenRAIL-M)로 만든 기계 음성에 로봇 효과를 더한 것입니다. 특정한 사람의 목소리를 복제하지 않았습니다.

코드와 문서의 모든 권리는 저에게 있습니다. 포트폴리오로 공개한 저장소입니다. 언리얼 엔진과 Lyra 파일은 들어 있지 않으며, 각각 [Unreal Engine EULA](https://www.unrealengine.com/eula/unreal)와 [Fab 스탠다드 라이선스](https://www.fab.com/eula)를 따릅니다. Epic Games와는 관계없는 개인 프로젝트입니다.

Unreal® and Unreal Engine® are trademarks or registered trademarks of Epic Games, Inc. in the United States of America and elsewhere.
