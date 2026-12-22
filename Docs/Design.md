# LyraAgentWingman 설계 근거 (M2 기준)

`AgentWingman`의 내비메시 재빌드, 스키마·파서, 이동 실행기, 로컬 LLM 지연 실측, 녹화/재생 구조가 어떤 엔진·Lyra 코드와 실험에 근거하는지 정리한 문서입니다. 경로는 Unreal Engine 5.8 / Lyra Starter Game 기준입니다.

[README로 돌아가기](../README.md) · [상세 계획](Roadmap.md)

---

## 1. 원칙과 격리

- **바닐라 Lyra 무수정**: 코드와 에셋은 모두 `Plugins/GameFeatures/AgentWingman/` 안에 둡니다. `AgentWingman.uplugin`에 `EnabledByDefault: true`, `BuiltInInitialFeatureState: "Registered"`를 넣어 `.uproject`를 고치지 않아도 모듈이 빌드되고 등록됩니다(`PluginManager.cpp:421~435`).
- **경험 한정 활성화**: `UGameInstanceSubsystem`이나 `UWorldSubsystem`은 모든 경험과 월드에서 생성되므로, 요청 수명·컨텍스트·동료 스폰은 전용 경험의 `ActionSet`(`LAS_AgentWingman`)으로 붙는 `UAIAgentGameStateComponent`에 둡니다. 다른 경험이나 프론트엔드 맵에서는 플러그인이 `Active`가 되지 않습니다.
- **Lyra 설정 파일 보호**: `UAIAgentSettings`는 `config=AgentWingman`만 쓰고 `defaultconfig`를 쓰지 않습니다(`defaultconfig`가 있으면 프로젝트 설정 창이 Lyra의 `Config/Default*.ini`를 수정하려 듦, `SSettingsEditor.cpp:396~415`).
- **Lyra 비공개 클래스 제약**: `ALyraPlayerBotController`, `ULyraBotCreationComponent`, `ULyraQuickBarComponent`, `ULyraGameplayAbility_RangedWeapon` 등은 `LYRAGAME_API`가 없어 플러그인 C++에서 상속하거나 호출하면 링크 오류가 납니다. 엔진 부모 클래스(`AAIController`), BP 자식(`B_AI_Controller_AgentWingman`), 공개 API(`ULyraHealthComponent`, `ULyraTeamSubsystem`, `ALyraGameMode`)만 사용합니다.

### 컴포넌트 배치

| 구성 요소 | 수명·소유 | 역할 |
|---|---|---|
| `UAIAgentSubsystem` | `UGameInstanceSubsystem` | `IAIAgentProvider` 생성·전환(`Local`/`Gemini`/`Mock` + `Record`), HTTP 수명·취소, JSONL 측정 로그 |
| `UAIAgentGameStateComponent` | 전용 경험 `ActionSet` 부착 | 내비메시 재빌드·동료 스폰·팀 배정, 요청 수명, 월드 컨텍스트(`P1`/`W1`/`CP_1~3`), 대상 검증, 추월 방지 |
| `UAIAgentCommandComponent` | `LyraPlayerController` 부착 | `AgentWingman.Command` 수신, `HasAuthority()` 확인 후 GameState 컴포넌트로 전달(M6에서 `Server` RPC 예정) |
| `UAIAgentActionComponent` | 동료 `AAIController` 부착 | `MoveToTarget` 실행, `StopLogic`/`RestartLogic` BT 전환, 사망·빙의·목표 생존 감시 |
| `UAIAgentSettings` | `UDeveloperSettings` (`config=AgentWingman`) | 공급자 프로필, 동료 컨트롤러·거점 클래스, 이동 반경 |

---

## 2. UE 5.8 PIE 내비메시 런타임 재빌드

UE 5.8 에디터가 기존 Lyra 맵을 열 때 저장된 내비메시를 `maxTiles` 불일치로 폐기하고(`RecastNavMeshGenerator.cpp:5520~5528`), 게임 월드의 `ARecastNavMesh`는 `Static` 모드라 재빌드가 차단됩니다(`:5218~5222`). 그 결과 바닐라 봇조차 PIE에서 이동하지 않았습니다.

Lyra 원본 맵을 다시 저장하면 "바닐라 Lyra 무수정" 원칙이 깨지므로, 전용 경험이 로드된 직후 권한 쪽에서 아래 순서로 런타임 재빌드를 수행합니다([`AIAgentGameStateComponent.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentGameStateComponent.cpp) `StartNavRebuild`·`TickNavRebuild`).

1. `ARecastNavMesh::GetNumActiveTiles() > 0`이면 저장 내비메시가 살아 있으므로 건너뜁니다.
2. `NavMesh->MarkRequiresInitialRebuild()`: `Static`이어도 생성기와 옥트리를 허용합니다(`RecastNavMesh.cpp:4382`, `NavigationSystem.cpp:5290~5309`).
3. `UnregisterNavData` → `RequestRegistrationDeferred`: 런타임 생성 내비 데이터가 없으면 월드 초기화 때 파괴된 옥트리를 재등록 틱에서 다시 채웁니다(`NavigationSystem.cpp:1221, 1264~1268, 2817~2822`).
4. 옥트리 확보를 확인한 뒤 `OnNavigationGenerationFinishedDelegate`를 먼저 바인딩하고 `RebuildAll()`을 호출합니다(`NavigationData.cpp:605~626`). 실패 경로에서는 `ClearRequiresInitialRebuild()`로 원복합니다.

---

## 3. 단일 도구 스키마(`submit_plan`)와 엄격 파서 · 대상 검증

- **단일 도구 설계**: 여러 `tool_calls`의 반환 순서를 실행 순서로 보장하는 문서 근거가 없고, 로컬 모델은 `parallel_tool_calls`를 무시하는 경우가 있습니다. 그래서 계획 전체를 단계 배열로 받는 도구 하나(`submit_plan(reply, steps[])`)로 고정했습니다.
- **스키마 후처리**: `FJsonSchemaGenerator::UStructToJsonSchemaObject`는 기본값 메타데이터가 없는 필드를 전부 `required`에 넣고(`JsonSchemaGenerator.cpp:288~299`), 에디터 `UPROPERTY` 주석을 `description`으로 넣습니다(패키징 빌드에서는 빠짐). [`AIAgentPlanSchema.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentPlanSchema.cpp)는 생성된 JSON에서 금지 키워드(`$schema`, `$ref`, `$defs`, `anyOf`, `oneOf`, `allOf`, `title`, `default`)를 지우고 `required`, `description`, `action enum`을 코드 표로 덮어씁니다. 구조체 필드와 코드 키 표가 어긋나면 자동화 테스트(`AgentWingman.Plan.Schema`)가 바로 잡습니다.
- **엄격 파서**: `FJsonObjectConverter::JsonObjectToUStruct(..., bStrictMode=false)` 전에 [`AIAgentPlanParser.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentPlanParser.cpp)가 아래를 먼저 검사합니다.
  - 응답 단계: JSON 여부, `choices`/`message` 존재, 다중 `tool_calls` 거부, `submit_plan` 외 도구 거부. 도구를 부르지 않고 텍스트만 온 응답은 실패가 아니라 `TextOnly` 정식 분기로 처리합니다.
  - 인자 단계: 대소문자 구분 허용 키 검사, JSON 타입 검사, 필수 키(`steps`, `steps[].action`) 검사.
  - 구조 검증: 단계 수(최대 5), `reply`·ID 길이 제한, 행동별 필수·금지 필드(`MoveToTarget`은 `targetId` 필수·`durationSeconds` 금지 등), `durationSeconds` 범위(0초 초과 ~ 60초).
- **서버 대상 검증**: LLM에는 액터 이름 대신 짧은 ID(`P1`, `W1`, `CP_1~3`)와 동료 기준 거리(m)만 넘기고, 서버가 `ID → TWeakObjectPtr<AActor>` 맵을 들고 있습니다. 거점 번호는 액터 `GetName()` 정렬 순으로 매겨 PIE마다 일관되게 유지합니다. [`AIAgentWorldContext.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentWorldContext.cpp) `ValidatePlanTargets`가 실행 전에 모든 단계의 `TargetId`에 대해 목록 존재 여부, 자기 자신(`W1`) 이동 금지, `IsValid`·`ULyraHealthComponent::IsDeadOrDying()`을 검사합니다.

---

## 4. 이동 실행기와 BT · 사망 · 추월 예외 처리

[`AIAgentActionComponent.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentActionComponent.cpp)는 동료 컨트롤러에 붙어 `HasAuthority()`에서만 이동을 실행합니다.

- **BT 전환**: `PauseLogic`은 진행 중 이동과 포커스를 남겨 간섭하므로 쓰지 않습니다. 이동 시작 시 `StopLogic` → `StopMovement` → `ClearFocus`, 종료 뒤에는 **다음 틱에** `StopMovement` → `ClearFocus` → `RestartLogic`으로 복귀합니다(완료 콜백 안에서 바로 `RestartLogic`하면 같은 프레임에 BT가 새 `MoveTo`를 낼 수 있음).
- **이동 방향 보기**: Lyra 캐릭터는 이동 방향이 아니라 컨트롤 회전을 따릅니다. `Controller->bAllowStrafe`는 이동 요청 뒤에야 갱신되어 첫 구간에 BT가 남긴 `true`가 쓰이므로, `MoveTo` 전에 `Controller->bAllowStrafe = false`와 `MoveRequest.SetCanStrafe(false)`를 함께 설정합니다.
- **부분 경로 차단**: `MoveRequest.SetAllowPartialPath(false)`를 두어 도달 불가 목표가 `Success`로 보고되지 않게 막습니다.
- **이전 이동 Aborted 분리**: 이동을 교체하거나 정지하면 그 호출 안에서 이전 `MoveId`로 `Aborted` 콜백이 동기로 옵니다(`PathFollowingComponent.cpp:385~397`). `FinishMove`가 `ExpectedMoveId`를 먼저 무효화한 뒤 `StopMovement`를 호출해 교체(`Replaced`)와 실제 실패를 분리합니다.
- **사망·목표 소멸 감지**: Lyra 캐릭터는 사망 연출 동안 폰이 남아 있어 `OnPossessedPawnChanged`만으로는 늦습니다. `ULyraHealthComponent::OnDeathStarted`를 구독해 즉시 `WingmanDied`로 끝내고, 죽은 폰에는 `RestartLogic`을 부르지 않습니다(리스폰 시 봇 BP가 다시 시작). 이동 중 목표 액터 소멸·사망도 0.25초 타이머로 감시합니다.
- **추월 방지(`Superseded`)**: 느린 LLM 요청(예: Request 3)보다 뒤에 들어온 규칙 명령(예: Request 4)이 먼저 이동을 시작했을 때, 나중에 도착한 Request 3의 계획이 현재 이동을 덮어쓰지 않도록 `RequestId < LastMoveRequestId`이면 폐기합니다.

---

## 5. 로컬 LLM 지연 실측과 체감 지연 완화

Intel Arc A770 환경에서 Ollama 로컬 모델(OpenAI 호환 `/v1/chat/completions`)을 실측한 결과입니다.

- **PIE 밖 모델 비교(웜, 중앙값)**:
  - `lfm3:1.7b`: 2.44초 (의미 5/16)
  - `bonsai-2:4b`: 3.11초 (의미 16/16, 재측정 변동이 커서 보류)
  - `qwen3.5:9b` (`reasoning_effort=none`): 3.54초 (의미 12/16, 기본 모델로 채택)
  - `qwen3:4b`: `/v1`에서 thinking을 끌 수 없어 20~47초
  - 10토큰짜리 짧은 응답도 약 2.2초가 걸려 모델 교체만으로는 2초 이하가 어렵다고 판단했습니다.
- **PIE 실행 중 GPU 경합**: 같은 `qwen3.5:9b` 요청이 PIE 기본 렌더링 부하에서는 120초 타임아웃(59토큰에서 중단)까지 느려졌습니다. 콘솔로 `r.ScreenPercentage 25`, `t.MaxFPS 30`을 적용하면 19.11초(3.80토큰/초)로 내려왔습니다(PIE 밖 2.58초, 40토큰/초).
- **문장에 따른 차이(PIE 밖, `qwen3.5:9b`)**: 거리 값 5벌을 돌려 가며 가장 가까운 거점을 고르는지 봤습니다. "거리가 가장 짧은 거점으로 가"는 15/15, "제일 가까운 거점으로 이동해"는 11/15, "가장 가까운 거점으로 가줘"는 8/10, "go to the nearest control point"는 3/5였습니다. 틀릴 때는 다른 거점을 고르거나 단계를 객체가 아닌 문자열로 보냈습니다. 문자열로 온 답은 구조 검증에서 걸러지지만, 다른 거점을 고른 답은 지금 구조로는 막지 못합니다.
- **체감 지연 완화**:
  1. 명령 접수 직후 컨텍스트 생성 전에 `"라져!"` 화면 반응을 먼저 띄웁니다(`ackMs` < 1ms).
  2. `"따라와"`·`"follow me"`류 빈출 명령은 규칙 빠른 경로([`AIAgentRules.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentRules.cpp), `Provider=Rule`)로 LLM 호출 없이 `FAIAgentPlan`을 만들어 같은 프레임에 이동을 시작합니다(`moveStartMs` ~1.2ms). 검증과 실행 경로는 LLM 계획과 동일합니다.
- **녹화 중 관찰한 한계**: 대표 GIF에서 응답을 기다리는 20.95초 동안 동료가 Lyra 기본 BT로 계속 이동해, 응답 도착 시점에는 `CP_2` 쪽으로 꽤 이동한 상태였습니다(컨텍스트는 명령 시점 값). 대기 중에는 자리를 지키며 자기 방어만 하는 정책을 M3 `HoldPosition`과 함께 설계할 예정입니다.

---

## 6. 녹화/재생(Mock) 공급자 · 실수 방지 · 측정 로그

- **공급자 추상화**: `IAIAgentProvider` 아래에 `FAIAgentHttpProvider`(OpenAI 호환), `FAIAgentRecordingProvider`(응답 본문 녹화 래퍼), `FAIAgentReplayProvider`(Mock 재생)를 두고 [`AIAgentSubsystem.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentSubsystem.cpp)가 CVar로 전환합니다. 요청·응답 직렬화는 `IAIAgentWireFormat`으로 분리해 `ChatCompletions`를 구현했고 `Responses`는 인터페이스를 열어 두었습니다.
- **결정적 시나리오 ID**: `cmd_` + `SHA1(정규화 명령 UTF-8)` 앞 12자리로 파일 이름을 만듭니다([`AIAgentRecording.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentRecording.cpp)). `AgentWingman.Record 1`이면 `Saved/AgentWingman/Recordings/`에 저장하고, `Provider Mock`이면 저장 폴더 → 플러그인 `Tests/Recordings/` 순으로 읽어 네트워크 없이 재생합니다.
- **해시 비교 경고**: 녹화에 `schemaHash`, `promptHash`, `contextHash`(ID·종류 집합만, 거리 제외)를 저장해 재생 때 달라지면 로그로 경고합니다.
- **실수 방지**:
  - `AgentWingman.AllowCloud` 기본값 `0`: `localhost`/`127.0.0.1`/`[::1]` 외 호스트 요청을 코드에서 `CloudBlocked`로 차단합니다([`AIAgentHttpProvider.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentHttpProvider.cpp)).
  - API 키는 코드·ini·설정 클래스에 넣지 않고 `ApiKeyEnvVar` 이름의 환경 변수로만 읽어 `Authorization` 헤더에만 싣습니다.
  - 녹화 저장 직전 `ContainsSecretMarkers`가 `authorization`, `bearer `, `"headers"`, `api_key`, `x-goog-api-key` 흔적이 있으면 파일 쓰기를 거부합니다.
  - HTTP 콜백 시작에서 `IsInGameThread()`를 확인하고, 취소·종료 시 `InFlight`에서 제거해 늦은 응답을 버립니다.
- **JSONL 측정**: `Saved/AgentWingman/Metrics/metrics_<YYYYMMDD>.jsonl`에 요청 줄(`provider`, `model`, `elapsedSeconds`, `wallSeconds`, `ackMs`, `result`, 토큰 수 등)과 이동 줄(`event="move"`, `moveStartMs`, `moveEndMs`, `result`)을 기록합니다([`AIAgentMetrics.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentMetrics.cpp)).

---

## 7. 콘솔 명령 · CVar 및 자동화 테스트 24개

### 콘솔 명령 · CVar

| 이름 | 기본값 | 설명 |
|---|---|---|
| `AgentWingman.Command <텍스트>` | - | AI 동료에게 자연어 명령 전달 |
| `AgentWingman.Provider` | `""` (`Local`) | 공급자 전환(`Local`, `Gemini`, `Mock`, 빈 값이면 설정 `ActiveProfile`) |
| `AgentWingman.Record` | `0` | `1`이면 HTTP 응답을 `Saved/AgentWingman/Recordings/`에 녹화 |
| `AgentWingman.Replay.Delay` | `0` | `1`이면 Mock 재생 시 녹화 당시 경과 시간 재현 |
| `AgentWingman.Rules` | `1` | `1`이면 `"따라와"`·`"follow me"`류 명령을 규칙 빠른 경로로 처리 |
| `AgentWingman.AllowCloud` | `0` | `1`이면 원격 호스트(`localhost` 외) HTTP 요청 허용 |
| `AgentWingman.NavRebuild` | `1` | `1`이면 경험 로드 뒤 빈 `ARecastNavMesh` 런타임 재빌드 |
| `AgentWingman.Metrics` | `1` | `1`이면 요청·이동 결과를 JSONL로 기록 |
| `AgentWingman.Ping` | - | 서브시스템 로드 여부 확인 |
| `AgentWingman.DumpSchema` | - | `submit_plan` 도구 정의 JSON과 후처리 제거 키 로그 출력 |
| `AgentWingman.Debug.TimeoutOverride` | `0` | 0보다 크면 요청 제한 시간(초) 덮어쓰기(시험용) |
| `AgentWingman.Debug.ModelOverride` | `""` | 비어 있지 않으면 프로필 모델 이름 덮어쓰기(시험용) |
| `AgentWingman.Debug.ShowTargets` | - | 거점(`CP_n`)과 동료(`W1`) ID·거리 3D 디버그 표시 토글(Development 전용) |
| `AgentWingman.Debug.KillWingman` | - | 동료 폰 자멸(사망 예외 경로 테스트용, Development 전용) |

### 자동화 테스트 24개 (`AgentWingman.` 필터)

| 묶음 | 개수 | 검증 내용 |
|---|---:|---|
| `AgentWingman.Plan.*` | 4 | 정상 3단계 계획 파싱, `TextOnly` 분기, 잘못된 JSON·키·타입·범위·도구 19종 거부, 스키마 후처리·금지 키·구조체 왕복 |
| `AgentWingman.Provider.*` | 1 | Chat Completions 요청 본문·기능 플래그, `IsLocalHostUrl` 경계(IPv6·userinfo·서브도메인), 형식 팩토리 |
| `AgentWingman.Replay.*` | 7 | 시나리오 ID 정규화·SHA1 결정성, 녹화/재생 왕복·4xx·JSONL 측정 줄, 플러그인 고정 녹화 3건 검증, `NoRecording`·취소, 읽기 실패·비밀값 저장 차단, 기록기 스킵, 티커 비동기 완료 |
| `AgentWingman.Spawn.*` | 1 | 플러그인 [`DefaultAgentWingman.ini`](../Config/DefaultAgentWingman.ini) 로드 및 `WingmanControllerClass` 경로 확인 |
| `AgentWingman.Context.*` | 6 | 컨텍스트 JSON 형식, 대상 검증(없는 ID·대소문자·무효 포인터·자기 자신 이동·후속 단계), `contextHash` 결정성(거리·순서 무시), 거점 이름순 정렬, 단계 선택, 녹화 컨텍스트 해시 불일치 |
| `AgentWingman.Rules.*` / `Metrics.*` | 5 | 규칙 일치/불일치, 규칙 계획 구조·대상 검증, 추월(`IsSuperseded`) 판정, 요청 줄(`Rule`일 때 이전 모델명 미혼입)·이동 줄 JSON 형식 |
