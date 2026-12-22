# Changelog

## 문서 정리 (2026-12-22)

- README를 처음 보는 사람도 읽을 수 있게 다시 썼다. 개발 계획 표를 넣고, 문장에 따라 정확도가 달랐던 시험 결과와 아직 확인하지 못한 설치 과정을 적었다.
- 소스 주석에서 저장소에 없는 내부 문서 이름과 번호를 지웠다. 코드 동작은 바뀌지 않았다.

## M2 (2026-12-22): MoveToTarget 한 바퀴 · 규칙 빠른 경로 · 내비메시 재빌드

UE 5.8 PIE에서 자연어 명령을 받아 AI 동료가 실제로 이동하는 첫 번째 한 바퀴를 붙였다.

- **내비메시 런타임 재빌드·동료 스폰 (M2.1)**: UE 5.8 에디터가 저장 내비메시를 `maxTiles` 불일치로 폐기하고 게임 월드가 `Static`이라 바닐라 봇도 이동하지 않던 문제를, 경험 로드 뒤 권한 쪽에서 `MarkRequiresInitialRebuild` → `UnregisterNavData`/`RequestRegistrationDeferred`(옥트리 확보) → `RebuildAll`로 해결했다. 전용 경험 `ActionSet`으로 붙는 `UAIAgentGameStateComponent`가 동료 1기를 스폰하고 플레이어 팀으로 배정한다.
- **최소 월드 컨텍스트·대상 검증·이동 실행기 (M2.2)**: 요청 상태 관리를 GameState 컴포넌트로 옮기고, `P1`(플레이어)·`W1`(동료)·`CP_1~3`(거점, 이름순 번호)과 동료 기준 거리를 JSON으로 직렬화했다. 실행 전에 모든 단계의 `TargetId` 존재·자기 자신 이동 금지·생존(`IsDeadOrDying`)을 검사한다. `UAIAgentActionComponent`가 `StopLogic`/`RestartLogic` BT 전환, `bAllowStrafe=false` 방향 정렬, `SetAllowPartialPath(false)`, 이전 이동 `Aborted` 필터링, `OnDeathStarted` 사망 감지, 0.25초 목표 생존 감시를 수행한다. 녹화에 `contextHash`(ID·종류 집합)와 `promptHash` 비교 경고를 추가했다.
- **즉시 반응·규칙 빠른 경로·추월 방지·측정 (M2.3)**: 명령 접수 직후 화면 텍스트(`"라져!"`)를 띄우고(`ackMs` < 1ms), `"따라와"`·`"follow me"`류 명령을 LLM 호출 없이 `FAIAgentPlan`으로 바꾸는 `AIAgentRules`(`Provider=Rule`)를 추가했다. 느린 LLM 계획이 새 이동보다 늦게 도착했을 때 덮어쓰지 않도록 `Superseded` 판정을 넣었고, JSONL 측정 로그에 `ackMs`와 `move` 이벤트 줄(`moveStartMs`, `moveEndMs`, `result`)을 추가했다. 실제 로컬 LLM(`qwen3.5:9b`)과 규칙 경로 시연 GIF를 녹화했다. 자동화 테스트 24/24 통과.

## M1 (2026-12-21): 계획 스키마 · OpenAI 호환 HTTP 공급자 · 녹화/재생

LLM 호출, 응답 파싱, 녹화·재생(Mock) 경로를 만들었다.

- **단일 도구 스키마·엄격 파서 (M1.1)**: `submit_plan(reply, steps[])` 단일 도구 스키마를 `FJsonSchemaGenerator` 후처리로 생성하고, 대소문자 구분 키 검사·타입·행동별 필수/금지 필드·단계 수/길이/범위를 검증하는 파서를 구현했다. 도구 호출 없는 응답은 `TextOnly` 분기로 처리한다.
- **공급자 인터페이스·HTTP·로컬 LLM (M1.2)**: `IAIAgentProvider`와 `IAIAgentWireFormat`(Chat Completions 구현, Responses 자리 예약)을 분리해 OpenAI 호환 엔드포인트 프로필(`DefaultAgentWingman.ini`)로 Ollama·Gemini 호환을 같은 경로로 호출한다. `AgentWingman.AllowCloud`(기본 0)로 원격 요청을 코드에서 차단하고 API 키는 환경 변수 이름으로만 읽는다. A770 로컬 모델 비교 뒤 기본 모델을 `qwen3.5:9b` + `reasoning_effort=none`으로 정했다.
- **녹화/재생(Mock)·측정 (M1.3)**: 공급자를 감싸는 `FAIAgentRecordingProvider`와 `FAIAgentReplayProvider`(`Provider=Mock`), SHA1 기반 결정적 시나리오 ID, 저장 전 비밀값 흔적 검사, 일자별 JSONL 측정 로그(`Saved/AgentWingman/Metrics/`)를 추가했다. 고정 녹화 자료 3건 포함.

## M0 (2026-12-10): 바닐라 Lyra 무수정 GameFeature 뼈대

- `Plugins/GameFeatures/AgentWingman/` GameFeature 플러그인(`AgentWingmanRuntime` 모듈, `EnabledByDefault: true`, `BuiltInInitialFeatureState: "Registered"`)과 `UAIAgentSettings`(`config=AgentWingman`, `defaultconfig` 없음)를 구성해 Lyra 원본 파일 변경 0건으로 빌드·등록을 확인했다.
- 전용 경험과 `LAS_AgentWingman` ActionSet으로 컴포넌트가 전용 경험에서만 활성화되고 바닐라 프론트엔드·다른 경험에 간섭하지 않음을 PIE로 확인했다.
