# Changelog

## 문서 정리 (2026-12-29)

- README를 결과, 주요 코드, 구조, 되는 것과 안 되는 것 순서로 다시 썼다. 세부 측정값과 처리량 그래프는 `Docs/Design.md`로 옮겼다.
- 로드맵, 설계 문서, 변경 이력에서 작업할 때만 쓰던 말과 번호를 풀어 썼다.
- LLM 서버 성능 측정과 개선을 M7에 넣고 README와 로드맵에 계획을 적었다.
- 새로 받은 Lyra 5.8 프로젝트에 설치해 확인했다. 설치와 설정 설명은 `Docs/Setup.md`로 옮기고, API 키 없이 저장된 답으로 확인하는 순서를 넣었다.
- 외부 전송이 꺼져 있거나 저장된 답이 없을 때, 동료 머리 위에 영어 코드 대신 "외부 전송 꺼짐", "저장된 답 없음"을 보인다.
- 플러그인 의존 목록에 빠져 있던 `GameFeatures`를 넣어 빌드 경고를 없앴다.

## M3 다듬기 (2026-12-28): 동료 색 · 이동 중 반격 · 음성 입력과 대답

- **동료 색**: 같은 팀인 플레이어와 구별되게 동료 메시만 초록으로 칠한다. 팀은 바꾸지 않고, Lyra의 팀 표시 에셋 값을 읽어 실행 중에만 입힌다. `WingmanDisplayAsset` 설정으로 바꾸거나 끌 수 있다.
- **이동 중 반격, "탄약 없음" 표시**: 이동하거나 따라가는 동안에도 보이는 적을 쏜다. 이동은 멈추지 않고, 수류탄을 던질 때만 사격을 쉰다. `AgentWingman.FightWhileMoving 0`이면 전처럼 이동을 마칠 때까지 쏘지 않는다. 탄창과 예비 탄약이 모두 떨어지면 머리 위에 "탄약 없음"을 보인다.
- **음성 입력**: `V`를 누르고 말하면 이 PC의 whisper.cpp 서버가 글로 바꾸고, 글로 친 명령과 같은 길로 실행한다. 목소리는 이 PC 밖으로 보내지 않고 저장하지도 않는다. 말소리가 없는 녹음과 명령 낱말이 없는 글은 버리고 이유를 화면에 보인다. 규칙 명령과 자음·모음 하나만 다르게 들린 글은 그 명령으로 고치고, 말한 길이에 비해 글이 너무 길면 짧은 명령만 든 힌트로 한 번 더 인식한다. 서버를 켜는 `Tools/Voice/start_whisper_server.ps1`을 추가했다. 이 PC 주소 검사에서 `@`나 역슬래시가 든 주소가 통과하던 문제도 고쳤다.
- **음성 대답**: 동료가 명령에 대한 대답을 소리 내어 말한다. 이 PC의 합성 서버(Supertonic 3, CPU)가 만들고 로봇 효과를 더한다. "CP_1", "E1"은 "일번 거점", "적"으로 바꿔 읽는다. 긴 대답은 나눠 만들어 첫 소리를 앞당긴다. `V`를 누르거나 새 명령이 오면 말을 멈추고, 서버가 꺼져 있으면 글로만 답한다. `AgentWingman.Voice.Reply 0`으로 끈다.
- **두 줄 자막**: 내가 한 말과 동료의 대답을 화면 아래 가운데에 함께 보여 준다. 동료의 줄은 말이 끝날 때까지 남는다. 전에는 왼쪽 위의 디버그 글자였고, 실패하면 영어 이유 코드도 보였다.
- **잡담 대답**: 명령 낱말이 없는 말에는 동료가 농담을 잘하는 전우의 말투로 짧게 답한다. 이 요청에는 행동 도구를 넣지 않고, 계획이 돌아와도 실행하지 않는다. 최근 3번 주고받은 말을 기억해 이어지는 말에 답하고, 명령에는 이 기억을 넣지 않는다. 요청 간격, 글자 수, 기억 수, 주제, 켜고 끄기를 설정으로 조일 수 있다. 콘솔 `AgentWingman.Chat`.
- **다가가서 던지기**: 수류탄이 닿지 않거나 길이 막히면 바로 포기하지 않고 최대 8초 동안 적에게 다가가며 던질 자리를 찾는다. `GrenadeApproachSeconds` 설정으로 바꾼다.
- **시연 GIF 교체**: 목소리로 명령하는 장면, 따라다니며 반격하는 장면, 공급자 비교를 다시 찍었다.

## M3 (2026-12-27): 액션 큐 · 수류탄 · 자리 지키기 · 따라다니기 · 공급자 비교

여러 행동을 한 명령에 이어서 실행한다. 예: "적한테 수류탄 던지고 1번 거점으로 가서 지켜".

- **액션 큐**: 단계를 차례로 실행하고, 실패하거나 단계별 최대 시간을 넘기면 남은 단계를 버린다. 새 명령이 오면 진행 중인 큐를 교체한다. 플레이어에게 갈 때는 길이 이어지지 않아도 5m 안까지 가면 성공으로 본다. PIE 자동화용 에디터 전용 모듈 `AgentWingmanTests`를 추가했다.
- **자리 지키기와 자기 방어**: `HoldPosition`과 이동 노드가 없는 방어 BT를 넣어, 명령이 없거나 응답을 기다릴 때 동료가 다른 곳으로 가지 않게 했다. 적 대상 `E1`~`E3`(가까운 순)를 컨텍스트에 넣었다.
- **수류탄**: `UGA_AgentGrenade`와 `CastAbility`. 막히지 않는 궤적을 골라 던지고, 던지기 전에 대상 쪽으로 돌아선다. `OutOfRange`, `PathBlocked`, `TooClose`, `Cooldown`, `TargetLost`로 실패 이유를 나눈다.
- **규칙 명령 확대와 기본 공급자**: "N번 거점으로 가", "여기 지켜", "멈춰"를 규칙으로 처리한다. 클라우드 모델 세 개를 비교해 기본 공급자를 Gemini로 정했다.
- **복합 명령과 출처 표시**: 지시문을 보강하고 복합 명령을 녹화해 재생한다. 동료 머리 위에 하는 일과 그 행동을 정한 주체(LLM·규칙·저장된 답·게임 AI)를 표시한다.
- **따라다니기**: `FollowTarget`. 멀어지면 따라가고 가까우면 서서 방어한다. 플레이어가 리스폰하면 이어서 따라간다. 말하지 않은 지키기 시간은 코드가 뺀다.
- **공급자 비교**: 같은 요청 30회로 공급자를 다시 재는 도구(`Tools/Measure/`), vLLM 프로필, 공급자별로 녹화를 나눠 재생하는 `AgentWingman.Replay.Set`을 추가했다. 원격 vLLM 서버에 게임을 연결해 같은 30회를 게임 안에서도 쟀다. README 영상을 M3 기능으로 다시 찍어 바꾸고 처리량 그래프를 넣었다.

## 문서 정리 (2026-12-22)

- README를 처음 보는 사람도 읽을 수 있게 다시 썼다. 개발 계획 표를 넣고, 문장에 따라 정확도가 달랐던 시험 결과와 아직 확인하지 못한 설치 과정을 적었다.
- 소스 주석에서 저장소에 없는 내부 문서 이름과 번호를 지웠다. 코드 동작은 바뀌지 않았다.

## M2 (2026-12-22): 명령으로 이동하기 · 정해 둔 명령 바로 실행 · 내비메시 재빌드

UE 5.8 PIE에서 자연어 명령을 받아 AI 동료가 실제로 이동하는 것까지 처음으로 연결했다.

- **내비메시 런타임 재빌드·동료 스폰**: UE 5.8 에디터가 저장 내비메시를 `maxTiles` 불일치로 폐기하고 게임 월드가 `Static`이라 바닐라 봇도 이동하지 않던 문제를, 경험 로드 뒤 권한 쪽에서 `MarkRequiresInitialRebuild` → `UnregisterNavData`/`RequestRegistrationDeferred`(옥트리 확보) → `RebuildAll`로 해결했다. 전용 경험 `ActionSet`으로 붙는 `UAIAgentGameStateComponent`가 동료 1기를 스폰하고 플레이어 팀으로 배정한다.
- **최소 월드 컨텍스트·대상 검증·이동 실행기**: 요청 상태 관리를 GameState 컴포넌트로 옮기고, `P1`(플레이어)·`W1`(동료)·`CP_1~3`(거점, 이름순 번호)과 동료 기준 거리를 JSON으로 직렬화했다. 실행 전에 모든 단계의 `TargetId` 존재·자기 자신 이동 금지·생존(`IsDeadOrDying`)을 검사한다. `UAIAgentActionComponent`가 `StopLogic`/`RestartLogic` BT 전환, `bAllowStrafe=false` 방향 정렬, `SetAllowPartialPath(false)`, 이전 이동 `Aborted` 필터링, `OnDeathStarted` 사망 감지, 0.25초 목표 생존 감시를 수행한다. 녹화에 `contextHash`(ID·종류 집합)와 `promptHash` 비교 경고를 추가했다.
- **즉시 반응, 정해 둔 명령, 늦게 온 답 버리기, 측정**: 명령 접수 직후 화면 텍스트(`"라져!"`)를 띄우고(`ackMs` < 1ms), `"따라와"`·`"follow me"`류 명령을 LLM 호출 없이 `FAIAgentPlan`으로 바꾸는 `AIAgentRules`(`Provider=Rule`)를 추가했다. 느린 LLM 계획이 새 이동보다 늦게 도착했을 때 덮어쓰지 않도록 `Superseded` 판정을 넣었고, JSONL 측정 로그에 `ackMs`와 `move` 이벤트 줄(`moveStartMs`, `moveEndMs`, `result`)을 추가했다. 실제 로컬 LLM(`qwen3.5:9b`)과 규칙 경로 시연 GIF를 녹화했다. 자동화 테스트 24/24 통과.

## M1 (2026-12-21): 계획 스키마 · OpenAI 호환 HTTP 공급자 · 녹화/재생

LLM 호출, 응답 파싱, 녹화·재생(Mock) 경로를 만들었다.

- **단일 도구 스키마와 응답 검사**: `submit_plan(reply, steps[])` 단일 도구 스키마를 `FJsonSchemaGenerator` 후처리로 생성하고, 대소문자 구분 키 검사·타입·행동별 필수/금지 필드·단계 수/길이/범위를 검증하는 파서를 구현했다. 도구 호출 없는 응답은 `TextOnly` 분기로 처리한다.
- **공급자 인터페이스·HTTP·로컬 LLM**: `IAIAgentProvider`와 `IAIAgentWireFormat`(Chat Completions 구현, Responses 자리 예약)을 분리해 OpenAI 호환 엔드포인트 프로필(`DefaultAgentWingman.ini`)로 Ollama·Gemini 호환을 같은 경로로 호출한다. `AgentWingman.AllowCloud`(기본 0)로 원격 요청을 코드에서 차단하고 API 키는 환경 변수 이름으로만 읽는다. A770 로컬 모델 비교 뒤 기본 모델을 `qwen3.5:9b` + `reasoning_effort=none`으로 정했다.
- **녹화/재생(Mock)·측정**: 공급자를 감싸는 `FAIAgentRecordingProvider`와 `FAIAgentReplayProvider`(`Provider=Mock`), SHA1 기반 결정적 시나리오 ID, 저장 전 비밀값 흔적 검사, 일자별 JSONL 측정 로그(`Saved/AgentWingman/Metrics/`)를 추가했다. 고정 녹화 자료 3건 포함.

## M0 (2026-12-10): 바닐라 Lyra 무수정 GameFeature 뼈대

- `Plugins/GameFeatures/AgentWingman/` GameFeature 플러그인(`AgentWingmanRuntime` 모듈, `EnabledByDefault: true`, `BuiltInInitialFeatureState: "Registered"`)과 `UAIAgentSettings`(`config=AgentWingman`, `defaultconfig` 없음)를 구성해 Lyra 원본 파일 변경 0건으로 빌드·등록을 확인했다.
- 전용 경험과 `LAS_AgentWingman` ActionSet으로 컴포넌트가 전용 경험에서만 활성화되고 바닐라 프론트엔드·다른 경험에 간섭하지 않음을 PIE로 확인했다.
