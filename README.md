# LyraAgentWingman

언리얼 엔진 5.8의 Lyra 샘플에 AI 동료를 추가하는 플러그인입니다. "거리가 가장 짧은 거점으로 가"처럼 평소 말로 명령하면 동료가 알아듣고 움직입니다. 키를 누르고 목소리로 말하면 동료도 소리 내어 대답합니다.

혼자 만들고 있고 아직 완성 전입니다. 지금은 "적한테 수류탄 던지고 3번 거점으로 가서 지켜"처럼 여러 행동을 이어서 시킬 수 있습니다. 다음은 실패했을 때 다시 계획하는 기능입니다.

![목소리로 명령하자 적에게 수류탄을 던지고 3번 거점으로 가서 지키는 동료](Docs/media/m3_command.gif)

빨간색이 플레이어, 초록색이 동료입니다. 목소리로 한 명령을 Gemini가 1.3초 만에 세 단계 계획으로 바꾸고, 동료가 적에게 다가가 수류탄을 던진 뒤 3번 거점으로 갑니다. 가는 동안에도 적을 쏩니다. 배속은 없고, 중간의 5초는 잘라 냈습니다. 여러 번 찍어 끝까지 성공한 장면을 골랐고, 찍는 동안 플레이어는 무적, 적은 1명이었습니다.

[소리가 나는 전체 영상 보기 (유튜브, 2분 4초)](https://youtu.be/NyduxRcMyCU)

[설계와 측정 기록](Docs/Design.md) · [상세 계획](Docs/Roadmap.md) · [변경 이력](CHANGELOG.md) · [설치](#설치)

## 지금 되는 것

- 이동, 수류탄 투척, 자리 지키기, 따라다니기를 한 명령에 이어서 실행(최대 5단계)
- 명령이 없거나 LLM을 기다릴 때는 제자리에서 보이는 적과 싸우고, 이동하거나 따라가는 동안에도 적을 쏨
- 수류탄이 닿지 않거나 벽에 막히면 최대 8초 동안 적에게 다가가 던질 자리를 찾음
- 같은 팀인 플레이어와 구별되도록 동료만 초록색으로 표시
- "따라와", "따라다녀", "1번 거점으로 가", "여기 지켜", "멈춰"처럼 미리 정해 둔 명령은 LLM을 거치지 않고 바로 실행
- 동료 머리 위에 지금 하는 일과, 그 행동을 LLM·규칙·저장된 답·게임 AI 중 누가 정했는지 표시
- `V`를 누르고 말하면 내 PC에서 음성을 글로 바꿔 명령으로 실행(목소리는 외부로 보내지 않음)
- 동료가 "2번 거점으로 갈게"처럼 소리 내어 대답. 말은 기계가 만든 소리이고, 이 소리도 내 PC에서 만듦
- 명령이 아닌 말에는 짧게 답하고, 앞에서 나눈 말을 기억해 이어 감
- LLM은 Gemini, Claude, GPT, 로컬(Ollama) 중에서 골라 사용
- LLM 응답을 파일로 저장해 두고 나중에 LLM 없이 재생
- 응답 시간과 단계별 결과를 로그로 기록

명령은 말이나 콘솔로 입력합니다. 게임 안 입력창은 아직 없습니다. 동료는 명령에 대한 대답만 말하고, 도착했거나 도중에 막힌 것은 글자로만 알립니다. 사격은 동료가 알아서 하고, "저 적을 쏴" 같은 명령은 아직 없습니다. 수류탄은 다가가도 던질 길이 없거나 적이 6m보다 가까우면 던지지 않고, 이어지는 행동도 멈춥니다. 던진 뒤에는 수류탄이 어디 있는지 보지 않아서, 다음 장소로 가다가 자기 수류탄에 쓰러지는 일이 드물게 있습니다.

![따라다니면서 적을 쏘는 동료](Docs/media/m3_follow.gif)

목소리로 "따라다녀"라고 한 장면입니다. 정해 둔 명령이라 LLM을 부르지 않습니다. 가운데 6초는 잘라 냈습니다.

## 개발 계획

| 단계 | 내용 | 상태 |
| --- | --- | --- |
| M0 | 플러그인 뼈대, 전용 Experience | 완료 (2026-12-10) |
| M1 | LLM 연결, 응답 검사, 답 저장과 재생 | 완료 (2026-12-21) |
| M2 | 명령을 받아 이동하기, 정해 둔 명령 바로 실행 | 완료 (2026-12-22) |
| M3 | 여러 행동 이어서 하기, 수류탄, 자리 지키기, 따라다니기 | 완료 (2026-12-27) |
| M3 다듬기 | 동료 색, 이동 중 반격, 음성 명령과 대답, 다가가서 던지기 | 완료 (2026-12-28) |
| M4 | 실패했을 때 다시 요청하고 계획 고치기, 자기 수류탄 피하기 | 다음 작업 |
| M5 | 적, 엄폐물, 플레이어 시선 같은 주변 정보 전달 | 예정 |
| M6 | 멀티플레이 | 시간이 되면 진행 |
| M7 | 클라우드 LLM이 응답하지 않을 때 로컬 LLM으로 전환 | 예정 |
| M8 | 명령 입력창, 응답을 기다리는 동안의 연출(상태 표시는 M3에서 완료) | 예정 |
| M9 | 정해 둔 명령으로 성공률 측정, 문서 정리 | 예정 |

순서와 내용은 만들면서 바뀔 수 있습니다. 단계별 완료 기준은 [상세 계획](Docs/Roadmap.md)에 적어 두었습니다.

## 동작 방식

```mermaid
flowchart LR
  A[명령] --> B{정해 둔 명령인가}
  B -- 예 --> D[행동 계획]
  B -- 아니요 --> C[LLM] --> D
  D --> E[C++ 검사]
  E -- 통과 --> F[행동을 차례로 실행]
  E -- 실패 --> G[이유 표시]
```

LLM은 무엇을 할지 JSON으로 답하기만 하고, 실행은 C++가 합니다. LLM이 없는 거점을 대거나 형식에 맞지 않는 답을 할 때가 있어서, 실행 전에 행동 이름과 대상을 모두 검사합니다. 다만 실제로 있는 다른 거점을 잘못 고른 경우는 아직 걸러내지 못합니다.

답이 늦게 오는 경우도 처리했습니다. LLM을 기다리는 사이 "따라와"로 동료를 먼저 움직였다면, 뒤늦게 도착한 예전 계획은 버립니다.

Lyra 원본은 수정하지 않았습니다. 동료는 전용 Experience를 골랐을 때만 나오며, 명령 검사와 실행은 서버에서만 실행되게 해서 나중에 멀티플레이를 붙일 수 있게 했습니다.

코드는 `Source/AgentWingmanRuntime/`에 있고, 아래 파일부터 보시면 됩니다.

- [`AIAgentGameStateComponent.cpp`](Source/AgentWingmanRuntime/Private/AIAgentGameStateComponent.cpp): 명령을 받아 처리하는 흐름, 동료 스폰, 내비메시 재빌드
- [`AIAgentActionComponent.cpp`](Source/AgentWingmanRuntime/Private/AIAgentActionComponent.cpp): 행동을 차례로 실행, 도중에 동료가 죽거나 목표가 사라졌을 때의 처리
- [`GA_AgentGrenade.cpp`](Source/AgentWingmanRuntime/Private/GA_AgentGrenade.cpp), [`AIAgentGrenadeThrow.cpp`](Source/AgentWingmanRuntime/Private/AIAgentGrenadeThrow.cpp): 수류탄 어빌리티와 던질 궤적 계산
- [`AIAgentPlanParser.cpp`](Source/AgentWingmanRuntime/Private/AIAgentPlanParser.cpp): LLM 응답 검사
- [`AIAgentRecording.cpp`](Source/AgentWingmanRuntime/Private/AIAgentRecording.cpp), [`AIAgentReplayProvider.cpp`](Source/AgentWingmanRuntime/Private/AIAgentReplayProvider.cpp): LLM 답 저장과 재생

## 만들면서 겪은 문제

**봇이 전혀 움직이지 않았습니다.** 플러그인이 동작하지 않는 Lyra 기본 Experience에서도 마찬가지였습니다. 맵에 저장된 길찾기 데이터(내비메시)를 5.8 에디터가 버리고, 게임 중에는 다시 만들지 못하게 막혀 있는 것이 원인이었습니다. 맵을 다시 저장하면 Lyra 원본이 바뀌기 때문에, Experience가 로드된 뒤 플러그인에서 내비메시를 다시 만들도록 했습니다.

**Lyra의 수류탄을 AI가 쓸 수 없었습니다.** 원래 수류탄은 플레이어 카메라가 보는 쪽으로 날아갑니다. 동료용 어빌리티를 따로 만들어, 목표에 닿는 궤적을 여러 개 계산하고 벽에 막히지 않는 것을 골라 던지게 했습니다. 너무 가까이 던져 동료가 자기 수류탄에 다치는 것도 시험에서 발견해 최소 거리를 두었습니다.

**LLM 응답이 게임 중에 훨씬 느렸습니다.** 게임을 끄고 재도 가장 빠른 모델이 2.44초였고, 게임 중에는 6~24초가 걸렸습니다. 그래서 명령을 받으면 먼저 "라져!"라고 답하고, "따라와"처럼 자주 쓰는 명령은 미리 정해 두고 LLM 없이 처리하도록 바꿨습니다.

원인을 찾은 과정과 엔진 코드 위치는 [설계와 측정 기록](Docs/Design.md)에 있습니다.

## 테스트와 측정

자동화 테스트를 156개 만들었고, 모두 통과했습니다(2026-12-28). 55개는 코드만 확인하고, 101개는 화면 없이 게임을 실행해 동료가 실제로 이동하고 던지고 지키는지 봅니다. 던질 길이 막힌 경우, 도중에 동료나 적이 죽은 경우, 새 명령이 끼어든 경우처럼 실패하는 상황도 들어 있습니다. LLM은 부르지 않고, 저장해 둔 응답을 재생합니다. 움직임이 자연스러운지는 직접 플레이하며 확인했습니다. 목록은 [설계와 측정 기록](Docs/Design.md#자동화-테스트)에 있습니다.

아래는 이동 명령만 되던 때 로컬 LLM을 Intel Arc A770에서 잰 값입니다. 지시문이 지금과 달라 뒤의 비교표와 바로 견줄 수 없습니다.

| 상황 | 걸린 시간 | 비고 |
| --- | --- | --- |
| 게임을 끄고 LLM만 실행 | 중앙값 3.54초 | 모델을 미리 띄운 상태, 이동 기능을 넣기 전 요청으로 측정 |
| 게임 실행 중 | 6~24초 | 제한 시간 안에 답이 온 8회, 화면 설정은 통일하지 않음 |
| 정해 둔 명령("따라와") | 약 1.2ms | 이동을 시작할 때까지, 1회 측정 |

게임과 LLM이 GPU를 나눠 써서 플레이 중에는 많이 느립니다. 화면 설정을 낮추지 않았을 때는 120초 제한을 넘겨 실패한 적도 있습니다.

같은 뜻이라도 문장에 따라 결과가 달랐습니다. 게임을 끄고 시험했을 때 가장 가까운 거점을 정확히 고른 횟수는 "가장 가까운 거점으로 가줘"가 10번 중 8번, "거리가 가장 짧은 거점으로 가"가 15번 중 15번이었습니다.

수류탄, 이동, 지키기, 따라다니기가 섞인 문장 12종을 모델마다 30번 보내 비교했습니다(2026-12-27). 지시문과 도구 정의는 모두 같습니다.

![Gemini, vLLM, Ollama에 같은 명령을 보낸 장면](Docs/media/m3_compare.gif)

그중 세 모델에 같은 명령을 보낸 장면입니다. 따로 찍어 나란히 놓은 것이라, 정확한 비교는 여러 번 잰 아래 표를 봐 주세요. Gemini는 2.3초, 3.4초, 5.1초가 나온 세 장면 중 가장 빠른 것을 썼습니다. 표의 중앙값보다 느린데, 같은 날 요청이 몰렸다는 서버 오류(503)도 받아 서버가 붐빈 탓으로 보입니다. Ollama는 평소보다 두 배쯤 느렸고, 원인은 확인하지 못했습니다. vLLM은 Colab에 띄운 서버에 인터넷으로 연결했습니다. 첫 번째 답은 "지키기"를 빠뜨리고 이동만 해서, 두 번째로 찍은 것을 썼습니다.

| 모델 | 잰 곳 | 응답 시간 중앙값 | 계획이 맞은 횟수 |
| --- | --- | --- | --- |
| GPT-6 Luna | 게임 안 | 1.12초 | 30번 중 30번 |
| Claude Haiku 5.5 | 게임 안 | 1.26초 | 30번 중 30번 |
| Gemini 3.5 Flash-Lite (기본값) | 게임 안 | 1.44초 | 30번 중 30번 |
| 로컬 qwen3.5:9b (Ollama) | 게임 안 | 4.57초 | 30번 중 21번 |
| 로컬 qwen3.5:4b (Ollama) | 게임 밖 | 2.23초 | 30번 중 23번 |
| Qwen3.5-4B (vLLM, Colab 무료 GPU) | 게임 안 | 5.04초 | 30번 중 27번 |

클라우드 세 모델은 모두 맞혔고, 시간 차이는 잰 시각과 네트워크에 따라 뒤집힐 수 있는 정도입니다. 무료 등급이 있는 Gemini를 기본값으로 두었습니다. 로컬 모델은 거점 번호를 바꿔 답하거나 지키기를 빠뜨리는 일이 있었습니다.

vLLM은 Colab의 Tesla T4에 서버를 띄우고 게임에서 인터넷으로 연결해 잰 실험값입니다. 계획은 대체로 맞았지만, 30번 중 8번은 화면에 보여 주는 답 문장에 중국어 같은 다른 문자가 섞였습니다.

요청을 하나씩 보내면 느리지만 16개를 한꺼번에 보내면 vLLM의 처리량이 초당 0.17건에서 0.84건으로 늘었습니다. 게임 밖에서 따로 한 시험이고, 같은 시험에서 Ollama는 0.46건 그대로였습니다. 장비와 모델 정밀도가 달라 프로그램만의 차이는 아닙니다.

![동시에 보낸 요청 수에 따른 처리량](Docs/media/vllm_throughput.png)

음성은 제 녹음을 게임에 넣어 쟀습니다(2026-12-28). 명령 문장 10종을 3번씩 말한 녹음이고, 적 1명이 있는 게임을 실행한 상태입니다. 키를 뗀 뒤 글이 나올 때까지 중앙값 1.27초, 가장 길 때 2.47초였고, 10종 중 9종은 3번 모두 맞았습니다. 틀린 하나는 "1번 거점으로 가"이고, 3번 모두 다른 번호로 들렸습니다. 맵에 없는 4번으로 들리면 1번으로 고치지만, 2번이나 3번으로 들리면 그 거점으로 갑니다. 조용한 곳에서 한 사람이 녹음했고 인식기에 힌트로 준 문장과 시험 문장이 거의 같아서, 실제로 쓸 때의 정확도로 볼 수는 없습니다. 실제 마이크로 해 보니 짧은 "따라와"가 "따라봐"나 "2번 거점으로 가"로 들리기도 했습니다. 그래서 정해 둔 짧은 명령과 비슷하게 들리면 그 명령으로 고치고, 말이 짧은데 긴 문장이 나오면 한 번 더 인식합니다. 게임 밖에서 총소리를 섞어 쟀을 때는 10종 중 3~5종으로 떨어졌습니다.

동료의 대답은 정해 둔 명령을 받은 뒤 0.6~0.9초(6번 잰 중앙값, 가장 길 때 1.17초)에 첫 소리가 났습니다(2026-12-28). 45자쯤 되는 긴 대답은 글이 정해진 뒤 1.3~1.6초였습니다. 동료는 대답을 기다리지 않고 먼저 움직입니다. 소리를 만드는 짧은 동안에는 프레임 시간이 21~25% 늘어, 미리 정한 기준 20%를 조금 넘습니다. 자세한 값은 [설계와 측정 기록](Docs/Design.md#음성-대답)에 있습니다.

리슨 서버에서는 아직 돌려 보지 않았습니다.

## 설치

UE 5.8, Lyra Starter Game, Windows C++ 빌드 환경이 필요합니다. 자연어 명령까지 쓰려면 [Ollama](https://ollama.com/)나 Gemini API 키도 필요합니다.

1. 저장소를 Lyra 프로젝트의 `Plugins/GameFeatures/AgentWingman`에 넣습니다. 폴더 이름은 `AgentWingman`이어야 합니다.
2. `LyraEditor`를 Win64 Development로 빌드합니다. `.uproject`는 건드리지 않아도 됩니다.
3. 에디터에서 전용 Experience를 만듭니다. Lyra 에셋을 복제해야 해서 저장소에는 넣지 않았습니다.
   - ShooterCore의 `Experiences/B_LyraShooterGame_ControlPoints`를 복제해 `AgentWingman Content/Experiences`로 옮기고, 이름을 `B_AgentWingman_ControlPoints`로 바꿉니다. 원본은 저장하지 않습니다.
   - Game Features to Enable에 `AgentWingman`, Action Sets에 `LAS_AgentWingman`을 추가하고 저장합니다.
4. Editor Preferences의 Lyra Developer Settings에서 Experience Override를 `B_AgentWingman_ControlPoints`로 지정합니다. 같은 화면에서 봇 수를 0으로 덮어쓰면 확인하기 편합니다.
5. `L_Convolution_Blockout` 맵을 열고 Standalone으로 PIE를 시작합니다.
6. 콘솔에 `AgentWingman.Command 따라와`를 입력합니다. 여기까지는 LLM이 없어도 됩니다.
7. 자연어 명령은 아래에서 방식을 하나 고른 뒤 `AgentWingman.Command 적한테 수류탄 던지고 1번 거점으로 가서 지켜`처럼 입력합니다. 수류탄 명령에는 살아 있는 적이 필요하니 봇 수를 1 이상으로 둡니다.

### 방식별 설정 방법

방식은 콘솔의 `AgentWingman.Provider <이름>`으로 바꿉니다. API 키는 환경 변수에만 넣고, 넣은 뒤에는 에디터를 다시 켭니다. 외부로 나가는 방식은 실행할 때마다 `AgentWingman.AllowCloud 1`을 입력해야 요청을 보냅니다.

| 방식 | 이름 | 준비 | 외부 전송 |
| --- | --- | --- | --- |
| 저장된 답 재생 | `Mock` | 없음. 저장소에 든 LLM의 답을 그대로 다시 씀 | 없음 |
| Gemini (기본값) | `Gemini` | 환경 변수 `AGENTWINGMAN_GEMINI_KEY` | Google. 무료 등급은 보낸 내용이 제품 개선에 쓰임 |
| Claude | `Claude` | 환경 변수 `AGENTWINGMAN_CLAUDE_KEY` | Anthropic, 유료 |
| GPT | `OpenAI` | 환경 변수 `OPENAI_API_KEY` | OpenAI, 유료 |
| 로컬 Ollama | `Local` | `ollama pull qwen3.5:9b` | 없음 |
| vLLM 서버 | `vLLM` | 서버를 띄우고 `Config/DefaultAgentWingman.ini`의 vLLM 항목에 주소와 모델 입력 | localhost가 아니면 `AllowCloud 1` 필요 |

저장된 답이 있는 문장에만 답합니다. `AgentWingman.Provider Mock`을 입력하고 위 7번의 명령을 그대로 넣으면 LLM 없이 같은 계획이 실행됩니다.

vLLM은 도구 호출을 켜고 띄웁니다. 예:

```
vllm serve Qwen/Qwen3.5-4B --enable-auto-tool-choice --tool-call-parser qwen3_coder --default-chat-template-kwargs '{"enable_thinking": false}'
```

서버를 다른 컴퓨터에 둘 때는 vLLM에 API 키를 걸고, 설정의 `ApiKeyEnvVar`에 키를 넣은 환경 변수의 이름을 적습니다. 키 값은 설정 파일에 적지 않습니다. 키를 건 원격 서버와 게임을 연결해 명령이 실행되는 것까지 확인했습니다(2026-12-27).

### 음성으로 명령하기

[whisper.cpp](https://github.com/ggml-org/whisper.cpp)의 `whisper-server`와 한국어를 지원하는 모델이 필요합니다. 저는 `ggml-small-q8_0.bin`(264MB)을 CPU로 돌립니다. 게임을 시작하기 전에 PowerShell에서 서버를 켭니다.

```
Tools\Voice\start_whisper_server.ps1 -Server <whisper-server.exe 경로> -Model <모델 파일 경로>
```

게임에서 `V`를 누른 채 말하고 떼면 화면 아래에 알아들은 문장과 동료의 대답이 두 줄로 나오고 명령이 실행됩니다. 한 번에 10초까지 말할 수 있습니다. 목소리는 이 PC의 서버로만 보내고 파일로 저장하지 않습니다. 서버를 켜지 않아도 글 명령은 그대로 됩니다.

알아들은 글이 정해 둔 명령이 아니면 고른 LLM으로 보냅니다. 거점, 수류탄, 지켜 같은 명령 낱말이 하나도 없으면 잡담으로 보고, 동료는 짧게 대답만 하고 움직이지 않습니다. 최근에 주고받은 말 3번은 기억해서 "거긴 뭐가 맛있어?"처럼 이어서 물을 수 있습니다. 잡담도 LLM 요청을 하나씩 쓰며, `bChatEnabled=False`로 끌 수 있습니다. 키, 낱말, 잡담 설정은 `Config/DefaultAgentWingman.ini`에서 바꿉니다.

### 동료의 대답을 소리로 듣기

[sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx)와 numpy가 설치된 파이썬, 그리고 sherpa-onnx에서 배포하는 Supertonic 3 모델(int8, 129MB)이 필요합니다. 모델은 저장소에 들어 있지 않습니다. 게임을 시작하기 전에 PowerShell에서 서버를 켭니다.

```
Tools\Voice\start_reply_voice_server.ps1 -Python <python.exe 경로> -Model <모델 폴더 경로>
```

서버를 켜지 않으면 대답은 글자로만 나오고 나머지는 그대로 동작합니다. 소리를 끄려면 콘솔에 `AgentWingman.Voice.Reply 0`을 입력합니다. `V`를 누르거나 새 명령을 넣으면 동료는 하던 말을 멈춥니다.

### 그 밖에

`AgentWingman.Debug.ShowTargets`를 입력하면 거점 번호와 거리가 화면에 표시됩니다. 나머지 콘솔 명령은 [설계와 측정 기록](Docs/Design.md#7-콘솔-명령--cvar-및-자동화-테스트)에 정리했습니다. 자동화 테스트는 Session Frontend에서 `AgentWingman`으로 찾아 실행하면 됩니다.

새로 받은 Lyra 프로젝트에 처음부터 설치하는 과정은 아직 확인하지 못했습니다.

## 개발 과정

기획과 설계, 플레이 테스트는 직접 했고, 구현에는 Claude Code를, 소스 분석과 코드 검토에는 Google Antigravity를 활용했습니다.

## 라이선스

동료의 목소리는 [Supertonic 3](https://huggingface.co/supertone-oss-archive/supertonic-3) 모델(OpenRAIL-M)로 만든 기계 음성에 로봇 효과를 더한 것입니다. 특정한 사람의 목소리를 복제하지 않았습니다.

코드와 문서의 모든 권리는 저에게 있습니다. 포트폴리오로 공개한 저장소입니다. 언리얼 엔진과 Lyra 파일은 들어 있지 않으며, 각각 [Unreal Engine EULA](https://www.unrealengine.com/eula/unreal)와 [Fab 스탠다드 라이선스](https://www.fab.com/eula)를 따릅니다. Epic Games와는 관계없는 개인 프로젝트입니다.

Unreal® and Unreal Engine® are trademarks or registered trademarks of Epic Games, Inc. in the United States of America and elsewhere.
