# LyraAgentWingman 설계 근거 (M3 기준)

`AgentWingman`의 내비메시 재빌드, 스키마·파서, 액션 큐와 수류탄, 공급자 비교, 녹화/재생 구조가 어떤 엔진·Lyra 코드와 실험에 근거하는지 정리한 문서입니다. 경로는 Unreal Engine 5.8 / Lyra Starter Game 기준입니다.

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
| `UAIAgentSubsystem` | `UGameInstanceSubsystem` | `IAIAgentProvider` 생성·전환(`Local`/`Gemini`/`Claude`/`OpenAI`/`vLLM`/`Mock` + `Record`), HTTP 수명·취소, JSONL 측정 로그 |
| `UAIAgentGameStateComponent` | 전용 경험 `ActionSet` 부착 | 내비메시 재빌드·동료 스폰·팀 배정, 요청 수명, 월드 컨텍스트(`P1`/`W1`/`CP_1~3`/`E1~3`), 대상 검증, 늦게 온 답 버리기 |
| `UAIAgentCommandComponent` | `LyraPlayerController` 부착 | `AgentWingman.Command` 수신, `HasAuthority()` 확인 후 GameState 컴포넌트로 전달(M6에서 `Server` RPC 예정) |
| `UAIAgentActionComponent` | 동료 `AAIController` 부착 | 계획을 큐로 받아 `MoveToTarget`·`CastAbility`·`HoldPosition`·`FollowTarget`을 차례로 실행, BT 전환, 사망·빙의·목표 생존 감시 |
| `UAIAgentStatusComponent` | 플레이어 쪽 화면 | 동료 머리 위에 하는 일과 명령의 출처(`[LLM · Gemini 1.4초]`, `[규칙]`, `[저장된 답 · vLLM]`, `[게임 AI]`) 표시 |
| `UAIAgentVoiceComponent` | 로컬 플레이어 컨트롤러(`UAIAgentCommandComponent`가 만듦) | 말하기 키, 녹음, 인식 요청, 들은 글 검사 뒤 `SubmitUserCommand`로 전달, 화면 아래 두 줄(내 말, 동료의 말) 표시 |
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

## 3. 단일 도구 스키마(`submit_plan`)와 응답 검사 · 대상 검증

- **단일 도구 설계**: 여러 `tool_calls`의 반환 순서를 실행 순서로 보장하는 문서 근거가 없고, 로컬 모델은 `parallel_tool_calls`를 무시하는 경우가 있습니다. 그래서 계획 전체를 단계 배열로 받는 도구 하나(`submit_plan(reply, steps[])`)로 고정했습니다.
- **스키마 후처리**: `FJsonSchemaGenerator::UStructToJsonSchemaObject`는 기본값 메타데이터가 없는 필드를 전부 `required`에 넣고(`JsonSchemaGenerator.cpp:288~299`), 에디터 `UPROPERTY` 주석을 `description`으로 넣습니다(패키징 빌드에서는 빠짐). [`AIAgentPlanSchema.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentPlanSchema.cpp)는 생성된 JSON에서 금지 키워드(`$schema`, `$ref`, `$defs`, `anyOf`, `oneOf`, `allOf`, `title`, `default`)를 지우고 `required`, `description`, `action enum`을 코드 표로 덮어씁니다. 구조체 필드와 코드 키 표가 어긋나면 자동화 테스트(`AgentWingman.Plan.Schema`)가 바로 잡습니다.
- **응답 검사**: `FJsonObjectConverter::JsonObjectToUStruct(..., bStrictMode=false)` 전에 [`AIAgentPlanParser.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentPlanParser.cpp)가 아래를 먼저 검사합니다.
  - 응답 단계: JSON 여부, `choices`/`message` 존재, 다중 `tool_calls` 거부, `submit_plan` 외 도구 거부. 도구를 부르지 않고 텍스트만 온 응답은 실패가 아니라 `TextOnly` 정식 분기로 처리합니다.
  - 인자 단계: 대소문자 구분 허용 키 검사, JSON 타입 검사, 필수 키(`steps`, `steps[].action`) 검사.
  - 구조 검증: 단계 수(최대 5), `reply`·ID 길이 제한, 행동별 필수·금지 필드(`MoveToTarget`은 `targetId` 필수·`durationSeconds` 금지 등), `durationSeconds` 범위(0초 초과 ~ 60초).
- **서버 대상 검증**: LLM에는 액터 이름 대신 짧은 ID(`P1`, `W1`, `CP_1~3`, 가까운 적부터 `E1~3`)와 동료 기준 거리(m)만 넘기고, 서버가 `ID → TWeakObjectPtr<AActor>` 맵을 들고 있습니다. 거점 번호는 액터 `GetName()` 정렬 순으로 매겨 PIE마다 일관되게 유지합니다. [`AIAgentWorldContext.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentWorldContext.cpp) `ValidatePlanTargets`가 실행 전에 모든 단계의 `TargetId`에 대해 목록 존재 여부, 자기 자신(`W1`) 이동 금지, `IsValid`·`ULyraHealthComponent::IsDeadOrDying()`을 검사합니다. 허용하지 않은 어빌리티나 순서가 하나라도 있으면 계획 전체를 거절합니다. 일부만 실행하면 말한 순서와 달라지기 때문입니다.
- **말하지 않은 시간 빼기**: 모델이 "지켜"에 없던 30초나 60초를 붙이는 일이 있어, 명령 원문에 시간 표현이 없으면 마지막 `HoldPosition`의 시간을 코드가 뺍니다(로그 `Plan adjusted`). 지시문으로 막는 것만으로는 부족했습니다.

---

## 4. 액션 큐와 실행

[`AIAgentActionComponent.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentActionComponent.cpp)는 동료 컨트롤러에 붙어 `HasAuthority()`에서만 실행합니다. 단계의 순서와 종료 판정은 월드가 필요 없는 [`AIAgentActionQueue.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentActionQueue.cpp)로 나눠 단위 시험을 할 수 있게 했습니다.

### 큐

- 계획 하나가 큐 하나입니다. 단계가 실패하거나 최대 시간을 넘기면 남은 단계를 버리고, 새 명령이 오면 진행 중인 큐를 `Replaced`로 끝냅니다.
- 다음 단계는 항상 다음 틱에 시작합니다. 완료 콜백 안에서 새 이동을 걸면 이전 이동의 콜백과 섞입니다.
- `HoldPosition`이 마지막 단계면 자리를 잡은 순간 성공으로 끝나고 새 명령까지 그 자리를 지킵니다. 중간 단계면 시간이 있어야 합니다.
- `FollowTarget`은 스스로 끝나지 않습니다. 5m보다 멀어지면 출발하고, 가까우면 서서 방어합니다. 길이 끊기면 1초마다 다시 찾고, 플레이어가 죽으면 기다렸다가 새 폰을 따라갑니다.

### 명령이 없을 때

M2에서는 LLM 응답을 기다리는 약 21초 동안 동료가 Lyra 기본 BT로 다른 거점까지 가 버렸습니다. 이동 노드가 없는 전용 BT(`BT_AgentWingman_Defend`)를 만들어, 명령이 없거나 응답을 기다리거나 자리를 지킬 때는 제자리에서 조준·사격·재장전만 합니다. 봇의 시야가 앞쪽 좌우 90도라 등 뒤의 적은 알아채지 못합니다.

### 수류탄

Lyra의 `GA_Grenade`는 플레이어 카메라와 컨트롤 회전으로 방향을 정해 AI가 그대로 쓸 수 없습니다. 전용 어빌리티 `UGA_AgentGrenade`를 만들고 투사체·쿨다운·몽타주는 Lyra 것을 재사용합니다.

- 속도를 2500 이하에서 바꿔 가며 신관 2초 안에 닿는 궤적 후보를 만들고, 낮은 것부터 경로를 검사해 막히지 않는 첫 후보로 던집니다. 앞을 2.5m 벽으로 막은 시험에서 13개 중 9개가 막혀 더 높은 궤적을 골랐고, 15m 거리에서 목표와 1.2m 떨어져 터졌습니다.
- 닿지 않거나(`OutOfRange`) 모두 막히면(`PathBlocked`) 바로 포기하지 않고 최대 8초 동안 대상에게 다가가며 0.25초마다 다시 잽니다. 다가가는 동안에는 보이는 적을 쏘고, 던질 수 있으면 멈춰서 다시 조준해 던집니다. 시간 안에 안 되면 그 이유로 실패합니다.
- 6m보다 가까우면 `TooClose`로 거절합니다. 3m 앞에 던졌을 때 동료 자신의 체력이 100에서 12로 줄어 하한을 두었습니다.
- 던지기 전에 대상 쪽으로 돌아서고, 그 사이 대상이 죽으면 `TargetLost`로 끝냅니다.
- 한계: 보이지 않는 `BlockingVolume`도 막힌 것으로 셉니다.
- 한계: 6m 하한은 던질 때만 봅니다. 던진 뒤에는 수류탄의 위치를 보지 않고 다음 단계로 이동하므로, 목표에 닿지 못한 수류탄 쪽으로 걸어가 스스로 쓰러질 수 있습니다. 직접 플레이한 기록의 폭발 25번 중 1번에서 확인했고, 2번은 그렇게 추정합니다.
- 다가가기를 넣은 이유: 처음에는 한 번만 재고 바로 거절했습니다. 직접 플레이한 복합 명령 7번 중 6번은 계획이 맞았는데도 투척이 거절됐습니다(막힘 4, 거리 초과 2).

### 이동

- **BT 전환**: `PauseLogic`은 진행 중 이동과 포커스를 남겨 간섭하므로 쓰지 않습니다. 수류탄을 던지는 단계에서만 `StopLogic` → `StopMovement` → `ClearFocus`로 멈추고, 다음 단계의 이동을 걸기 전에 다시 켭니다. 투척으로 큐가 끝나면 **다음 틱에** `StopMovement` → `ClearFocus` → `RestartLogic`으로 복귀합니다(완료 콜백 안에서 바로 `RestartLogic`하면 같은 프레임에 BT가 새 `MoveTo`를 낼 수 있음).
- **이동 중 반격**: 방어 BT에 이동 노드가 없어서, 이동하는 동안 켜 두어도 이동 요청과 부딪히지 않습니다. 적이 보이면 BT의 `Gameplay` 포커스가 이동 포커스를 이겨 적을 보며 옆걸음으로 가고, 적이 사라지면 다시 진행 방향을 봅니다. `BTS_SetFocus`는 가지가 켜질 때만 포커스를 걸기 때문에, 이동을 시작하거나 지키기로 넘어갈 때 실행기가 이 포커스를 지우지 않습니다. 같은 53m 길을 끄고 켠 채 5번씩 간 시험(렌더링 없음)에서 도착 시간 중앙값은 둘 다 7.99초였습니다.
- **이동 방향 보기**: Lyra 캐릭터는 이동 방향이 아니라 컨트롤 회전을 따릅니다. `Controller->bAllowStrafe`는 이동 요청 뒤에야 갱신되어 첫 구간에 BT가 남긴 `true`가 쓰이므로, `MoveTo` 전에 `Controller->bAllowStrafe = false`와 `MoveRequest.SetCanStrafe(false)`를 함께 설정합니다.
- **부분 경로 차단**: `MoveRequest.SetAllowPartialPath(false)`를 두어 도달 불가 목표가 `Success`로 보고되지 않게 막습니다. 플레이어에게 갈 때만 예외로, 길이 이어지지 않아도 5m 안까지 갈 수 있으면 거기까지 갑니다.
- **이전 이동 Aborted 분리**: 이동을 교체하거나 정지하면 그 호출 안에서 이전 `MoveId`로 `Aborted` 콜백이 동기로 옵니다(`PathFollowingComponent.cpp:385~397`). 기다리던 ID를 먼저 무효화한 뒤 `StopMovement`를 호출해 교체(`Replaced`)와 실제 실패를 분리합니다.
- **사망·목표 소멸 감지**: Lyra 캐릭터는 사망 연출 동안 폰이 남아 있어 `OnPossessedPawnChanged`만으로는 늦습니다. `ULyraHealthComponent::OnDeathStarted`를 구독해 즉시 `WingmanDied`로 끝내고, 죽은 폰에는 `RestartLogic`을 부르지 않습니다(리스폰 시 봇 BP가 다시 시작). 이동 중 목표 액터 소멸·사망도 0.25초 타이머로 감시합니다.
- **늦게 온 답 버리기(`Superseded`)**: 느린 LLM 요청(예: Request 3)보다 뒤에 들어온 규칙 명령(예: Request 4)이 먼저 이동을 시작했을 때, 나중에 도착한 Request 3의 계획이 현재 행동을 덮어쓰지 않도록 요청 번호를 비교해 폐기합니다. "멈춰"는 응답을 기다리던 명령도 함께 버립니다.

---

## 5. 로컬 LLM 지연 실측과 체감 지연 완화

Intel Arc A770 환경에서 Ollama 로컬 모델(OpenAI 호환 `/v1/chat/completions`)을 실측한 결과입니다.

- **PIE 밖 모델 비교(웜, 중앙값)**:
  - `lfm3:1.7b`: 2.44초 (의미 5/16)
  - `bonsai-2:4b`: 3.11초 (의미 16/16, 재측정 변동이 커서 보류)
  - `qwen3.5:9b` (`reasoning_effort=none`): 3.54초 (의미 12/16, 기본 모델로 채택)
  - `qwen3:4b`: `/v1`에서 thinking을 끌 수 없어 20~47초
  - 10토큰짜리 짧은 응답도 약 2.2초가 걸려 모델 교체만으로는 2초 이하가 어렵다고 판단했습니다.
- **PIE 실행 중 GPU 경합**: 같은 `qwen3.5:9b` 요청이 PIE 기본 렌더링 부하에서는 120초 타임아웃(59토큰에서 중단)까지 느려졌습니다. 콘솔로 `r.ScreenPercentage 25`, `t.MaxFPS 30`을 적용하면 19.11초(3.80토큰/초)로 내려왔습니다(PIE 밖 2.58초, 40토큰/초). 이동 명령만 되던 때 제한 시간 안에 답이 온 8회는 6~24초였습니다(화면 설정은 통일하지 않음).
- **문장에 따른 차이(PIE 밖, `qwen3.5:9b`)**: 거리 값 5벌을 돌려 가며 가장 가까운 거점을 고르는지 봤습니다. "거리가 가장 짧은 거점으로 가"는 15/15, "제일 가까운 거점으로 이동해"는 11/15, "가장 가까운 거점으로 가줘"는 8/10, "go to the nearest control point"는 3/5였습니다. 틀릴 때는 다른 거점을 고르거나 단계를 객체가 아닌 문자열로 보냈습니다. 문자열로 온 답은 구조 검증에서 걸러지지만, 다른 거점을 고른 답은 지금 구조로는 막지 못합니다.
- **체감 지연 완화**:
  1. 명령 접수 직후 컨텍스트 생성 전에 `"라져!"` 화면 반응을 먼저 띄웁니다(`ackMs` < 1ms).
  2. `"따라와"`·`"come here"`처럼 자주 쓰는 명령은 정해 둔 규칙([`AIAgentRules.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentRules.cpp), `Provider=Rule`)으로 LLM 호출 없이 `FAIAgentPlan`을 만들어 같은 프레임에 이동을 시작합니다(`moveStartMs` ~1.2ms). 검증과 실행 경로는 LLM 계획과 동일합니다.
- **클라우드 모델 첫 비교(PIE 실행 중, 명령 5개 × 2회, 2026-12-27, 옛 지시문)**: OpenAI 호환 `/chat/completions`로 같은 요청을 보냈습니다. 시간은 HTTP 왕복입니다.
  - `gemini-3.5-flash-lite`: 중앙값 0.63초(0.55~1.11초), 단계 8/10, 기본 공급자로 채택
  - `claude-haiku-5-5`: 1.12초(1.01~1.76초), 10/10
  - `gpt-6-luna`(`reasoning_effort=none`): 2.12초(1.31~3.15초), 10/10
  - Gemini의 오답 2회는 `HoldPosition`을 겹쳐 낸 계획입니다. 표본은 모델마다 10회입니다.

### 공급자 비교 (2026-12-27, 지금 지시문)

문장 12종을 공급자마다 30회 보냈습니다. 지시문·도구 정의·정답 기준이 모두 같고, 정답은 재기 전에 [`requests.json`](../Tools/Measure/requests.json)에 고정했습니다. 시간 초과, 형식 오류, 도구를 부르지 않은 답은 오답으로 셉니다. 위의 첫 비교는 지시문이 달라 이 표와 순위를 매기지 않습니다.

| 모델 | 잰 곳 | 정답 | 중앙값 (최소~최대) | 평균 토큰 입력/출력 |
|---|---|---:|---:|---:|
| `gpt-6-luna` | PIE, 인터넷 포함 | 30/30 | 1.12초 (0.77~3.08) | 959/59 |
| `claude-haiku-5-5` | PIE, 인터넷 포함 | 30/30 | 1.26초 (0.81~1.89) | 1670/229 |
| `gemini-3.5-flash-lite` | PIE, 인터넷 포함 | 30/30 | 1.44초 (0.70~4.87) | 956/65 |
| `qwen3.5:9b` Ollama Q4_K_M, Arc A770 | PIE, 게임과 GPU 공유 | 21/30 | 4.57초 (2.61~27.59) | 1171/86 |
| `qwen3.5:4b` Ollama Q4_K_M, Arc A770 | 게임 밖 | 23/30 | 2.23초 (1.72~2.79) | - |
| `Qwen/Qwen3.5-4B` vLLM float16, Tesla T4 | PIE, Colab 서버까지 인터넷 포함 | 27/30 | 5.04초 (3.25~8.03) | 1173/87 |
| 〃 (vLLM 0.36.0) | Colab 노트북 안, 인터넷 지연 없음 | 25/30 | 5.99초 (3.58~8.17) | - |

- 모델마다 한 시간대에 30회만 쟀습니다. 클라우드 세 모델의 시간 차이는 시각과 네트워크 차이로 뒤집힐 수 있습니다. Claude와 GPT는 화면 렌더링을 끄고 쟀고, Gemini는 렌더링을 켰는지 기록하지 않았습니다. `qwen3.5:9b`는 렌더링을 켰고, 최댓값에는 모델을 메모리에 올리는 시간이 들어 있습니다.
- 로컬 모델의 오답은 "1번 거점"에 `CP_3`을 대거나, 지키기를 빠뜨리거나, "돌아와"를 계속 따라다니기로 바꾼 것입니다. 다른 거점을 댄 답은 실제로 있는 대상이라 실행 전 검사로 걸러지지 않습니다.
- vLLM 두 줄은 서로 다른 Colab 실행입니다. 인터넷을 거친 쪽이 더 짧게 나왔지만, 30회씩이라 빠르다고 볼 근거는 아닙니다. 게임 안 측정은 렌더링을 끄고 쟀고, 27회를 보낸 뒤 시험 준비 단계가 멈춰 남은 3회를 이어서 보냈습니다. 오답은 "가서 지켜"에서 이동을 빠뜨린 것 1회, "여기서 10초만 기다렸다가 3번 거점으로 가"에서 거점을 잘못 고른 것 2회입니다.
- vLLM의 4B 모델은 게임 안 30회 가운데 8회에서 답 문장(`reply`)에 중국어, 태국어 같은 다른 문자를 섞었습니다. 실행에는 `steps`만 쓰므로 동작에는 영향이 없지만, 화면에 보여 주기에는 맞지 않습니다.
- 비용: 쓴 토큰과 공개 단가로 계산하면 요청 1건에 Claude 약 $0.0003, GPT 약 $0.0001입니다. Gemini는 무료 등급으로 썼습니다. Ollama와 vLLM은 요청 요금이 없고 장비가 필요합니다.
- 인터넷: 클라우드 세 모델은 필요하고, Ollama는 모델을 받은 뒤에는 필요 없습니다. vLLM은 서버를 어디에 두는지에 달렸습니다.

**동시 요청** (단계마다 48건, 실패 0. 거리 값을 조금씩 바꿔 같은 요청이 되풀이되지 않게 함)

| 동시 요청 | vLLM 처리량 | vLLM 중앙값 / p95 | Ollama 4B 처리량 | Ollama 4B 중앙값 / p95 |
|---:|---:|---:|---:|---:|
| 1 | 0.17건/초 | 6.1 / 7.9초 | 0.46건/초 | 2.2 / 2.6초 |
| 4 | 0.59건/초 | 6.8 / 8.7초 | 0.46건/초 | 8.5 / 9.8초 |
| 8 | 0.83건/초 | 9.3 / 13.1초 | 0.46건/초 | 17.1 / 18.5초 |
| 16 | 0.84건/초 | 16.6 / 23.5초 | 0.45건/초 | 35.3 / 37.3초 |

![동시에 보낸 요청 수에 따른 처리량](media/vllm_throughput.png)

- vLLM은 여러 요청을 묶어 처리해 동시 8개까지 처리량이 늘고, 그 뒤로는 기다리는 시간만 늘었습니다. Ollama는 기본 설정 그대로이고, 처리량이 변하지 않아 차례로 처리한 것으로 보입니다.
- 두 값은 GPU(T4와 A770)와 정밀도(float16과 Q4_K_M)가 달라 서버 프로그램만의 차이로 볼 수 없습니다. vLLM은 메모리를 아끼려고 `--enforce-eager`로 띄웠고 프리픽스 캐시는 켰습니다.
- 측정 노트북은 [`vllm_colab.ipynb`](../Tools/Measure/vllm_colab.ipynb)입니다. 받은 응답 가운데 정답인 11문장을 녹화로 바꿔 게임에서 재생합니다. 정답을 골라 만든 녹화이므로 정확도와는 별개입니다. "여기서 10초만 기다렸다가 3번 거점으로 가"는 두 번 모두 틀려 녹화가 없습니다.
- **실시간 연결**: API 키를 건 원격 vLLM 서버에 게임을 연결해, "1번 거점에서 10초 지키고 나한테 돌아와"가 끝까지 실행되는 것을 PIE로 확인했습니다. 직접 해 본 3회 중 1회는 모델이 대상 없는 수류탄을 넣어 `AbilityNeedsTarget`으로, 1회는 `TargetInvalid`로 실행 전에 거절됐습니다.
- **비교 영상의 조건**: 세 모델을 따로 찍어 나란히 놓았습니다. Gemini는 2.3초, 3.4초, 5.1초가 나온 세 장면 중 가장 빠른 것을 썼습니다. 셋 다 표의 중앙값보다 느린데, 같은 날 요청이 몰렸다는 서버 오류(503)도 받아 서버가 붐빈 탓으로 보입니다. vLLM은 첫 번째 답이 "지키기"를 빠뜨려 두 번째 장면(5.2초)을 썼습니다. Ollama는 평소보다 두 배쯤 느렸고 원인은 확인하지 못했습니다.
- **응답을 기다리는 동안의 움직임**: M2 때 찍은 영상에서 응답을 기다리는 20.95초 동안 동료가 Lyra 기본 BT로 계속 이동해, 응답 도착 시점에는 `CP_2` 쪽으로 꽤 이동한 상태였습니다(컨텍스트는 명령 시점 값). M3에서 대기 중에는 제자리에서 방어만 하게 바꿨습니다(4절).

---

## 6. 녹화/재생(Mock) 공급자 · 실수 방지 · 측정 로그

이 절의 "녹화"는 LLM의 답을 파일로 저장하는 것입니다. 화면 녹화가 아니며, 게임 화면에는 "저장된 답"으로 표시됩니다.

- **공급자 추상화**: `IAIAgentProvider` 아래에 `FAIAgentHttpProvider`(OpenAI 호환), `FAIAgentRecordingProvider`(응답 본문 녹화 래퍼), `FAIAgentReplayProvider`(Mock 재생)를 두고 [`AIAgentSubsystem.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentSubsystem.cpp)가 CVar로 전환합니다. 요청·응답 직렬화는 `IAIAgentWireFormat`으로 분리해 `ChatCompletions`를 구현했고 `Responses`는 인터페이스를 열어 두었습니다.
- **결정적 시나리오 ID**: `cmd_` + `SHA1(정규화 명령 UTF-8)` 앞 12자리로 파일 이름을 만듭니다([`AIAgentRecording.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentRecording.cpp)). `AgentWingman.Record 1`이면 `Saved/AgentWingman/Recordings/`에 저장하고, `Provider Mock`이면 저장 폴더 → 플러그인 `Tests/Recordings/` 순으로 읽어 네트워크 없이 재생합니다. 같은 문장을 여러 공급자로 녹화하면 이름이 겹치므로 공급자마다 하위 폴더로 나누고 `AgentWingman.Replay.Set`으로 고릅니다. 고른 폴더에 녹화가 없으면 기본 폴더로 넘어가지 않고 실패합니다. 다른 모델의 응답을 보면서 그 공급자의 것으로 착각하는 일을 막기 위해서입니다.
- **해시 비교 경고**: 녹화에 `schemaHash`, `promptHash`, `contextHash`(ID·종류 집합만, 거리 제외)를 저장해 재생 때 달라지면 로그로 경고합니다.
- **실수 방지**:
  - `AgentWingman.AllowCloud` 기본값 `0`: `localhost`/`127.0.0.1`/`[::1]` 외 호스트 요청을 코드에서 `CloudBlocked`로 차단합니다([`AIAgentHttpProvider.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentHttpProvider.cpp)).
  - API 키는 코드·ini·설정 클래스에 넣지 않고 `ApiKeyEnvVar` 이름의 환경 변수로만 읽어 `Authorization` 헤더에만 싣습니다.
  - 녹화 저장 직전 `ContainsSecretMarkers`가 `authorization`, `bearer `, `"headers"`, `api_key`, `x-goog-api-key` 흔적이 있으면 파일 쓰기를 거부합니다.
  - HTTP 콜백 시작에서 `IsInGameThread()`를 확인하고, 취소·종료 시 `InFlight`에서 제거해 늦은 응답을 버립니다.
- **JSONL 측정**: `Saved/AgentWingman/Metrics/metrics_<YYYYMMDD>.jsonl`에 요청 줄(`provider`, `model`, `elapsedSeconds`, `wallSeconds`, `ackMs`, `result`, 토큰 수 등)과 이동 줄(`event="move"`), 단계 줄(`event="step"`)을 기록합니다([`AIAgentMetrics.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentMetrics.cpp)).

### 음성 입력

`V` 누름 → 마이크 → `V` 뗌 → 16kHz 모노 WAV(메모리) → 말소리 검사 → `whisper-server`(HTTP) → 글 검사 → 글 명령과 같은 경로.

- **입력**: 키 상태를 읽기만 하고 가로채지 않으며 Lyra 입력 에셋을 고치지 않습니다. 0.3초보다 짧으면 버리고 10초에서 끊습니다. 인식 중에 다시 누르면 앞 음성은 버립니다.
- **마이크**: `FAudioCapture::OpenAudioCaptureStream`은 export가 없어(`AudioCaptureCore.h:54`) 엔진이 등록한 `IAudioCaptureFactory`로 스트림을 엽니다. 변환은 뒤 스레드에서 합니다.
- **이 PC로만**: `127.0.0.1`, `localhost`, `[::1]`이 아니면 `AllowCloud 1`이어도 거절합니다. 소리는 디스크에 쓰지 않습니다.
- **지어낸 문장 막기**: 인식기는 무음이나 총소리에서도 "3번 거점으로 가." 같은 문장을 만듭니다. 인식기가 주는 "말이 아닐 확률"은 진짜 말(0.68)과 총소리(0.66)를 가르지 못했습니다. 그래서 보내기 전에 목소리처럼 높낮이가 있는 소리가 100ms 이상인지 보고, 받은 뒤에는 되풀이되는 글과 명령 낱말이 없는 글을 버립니다. 크게 들어온 총소리는 통과할 수 있습니다.
- **없는 거점**: 맵에 없는 번호는 실행하지 않습니다. "4번"만 "1번"으로 고칩니다(이 설정에서 "4번"은 "1번 거점"을 잘못 들은 경우에만 나왔습니다).
- **짧은 명령 고치기**: 짧은 말은 앞뒤 여백만 달라도 "따라와"가 "따라봐"로 나옵니다. 한국어 규칙 문장과 자음·모음 하나만 다르면(첫소리 ㄷ·ㄸ·ㅌ처럼 비슷한 소리는 같은 것으로 봄) 그 명령으로 바꾸고 화면에 원래 들은 글을 함께 보입니다. 거점 번호가 든 문장은 바꾸지 않습니다(`FindSimilarPhrase`).
- **힌트 문장이 튀어나오는 것 막기**: 인식기에 게임 명령을 힌트로 주어야 거점 문장을 알아듣지만, 짧은 말에서는 힌트의 문장이 그대로 결과로 나오기도 합니다("따라와" → "2번 거점으로 가"). 짧은 명령을 힌트의 끝에 두어 줄였습니다. 그래도 말한 길이에 비해 글이 너무 길면(`IsTooLongForSpeech`) 짧은 명령만 든 힌트로 한 번 더 인식하고, 짧은 규칙 명령이 나올 때만 그것을 씁니다. 이때 1.2초쯤 더 걸립니다.
- **측정**: JSONL의 `event="voice"` 줄에 녹음 길이, 변환·인식 시간, 결과, 들은 글, 요청 ID를 남깁니다.

2026-12-28 게임 안 측정(적 1명, 한 사람의 녹음을 마이크 대신 넣음, Ryzen 7 3700X, 스레드 8, `small-q8`, `audio_ctx` 768):

| 녹음 | 키 뗌 → 글 중앙값 | 최대 | 맞은 문장 | 맞은 발화 |
|---|---|---|---|---|
| 문장마다 3번(30개) | 1.27초 | 2.47초 | 9/10 | 27/30 |
| 남은 녹음(19개) | 1.28초 | 2.47초 | 9/10 | 18/19 |

문장부호와 "일번" 같은 숫자 표기만 다듬은 값입니다. "4번"을 "1번"으로 고치는 규칙은 이 녹음을 보고 만든 것이라 표에 넣지 않았습니다. 틀린 4개는 모두 "1번 거점으로 가"가 다른 번호로 들린 것입니다.

같은 녹음 49개의 조건을 바꿔 힌트 순서를 고치기 전과 비교했습니다(맞은 발화, 고치기 전 → 후, 조건마다 한 번 측정). 순서를 정할 때도 이 녹음을 썼습니다.

| 조건 | 짧은 명령(14개) | 나머지(35개) | 짧은 말이 거점 명령으로 들림 |
|---|---|---|---|
| 그대로 | 14 → 14 | 33 → 31 | 0 → 0 |
| 앞뒤 여백 없음 | 11 → 14 | 30 → 32 | 2 → 0 |
| 총소리를 섞음(말보다 10dB 작게) | 11 → 13 | 24 → 23 | 0 → 0 |

게임 밖에서 처음 인식기를 고를 때(힌트 순서를 고치기 전, 문장마다 3번)는 총소리를 말보다 10dB 작게 섞으면 10종 중 5종, 같은 크기로 섞으면 3종만 3번 모두 맞았습니다.

거점 번호를 잘못 듣는 문제는 남아 있습니다. 다시 인식하기는 이 녹음들에서 12번 돌았지만 결과를 바꾼 적은 없습니다.

### 음성 대답

대답이 정해짐 → 읽을 말로 바꿈 → 토막으로 나눔 → 이 PC의 합성 서버(HTTP) → 소리 다듬기(뒤 스레드) → 재생. 코드는 [`AIAgentSpeechComponent.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentSpeechComponent.cpp)와 [`AIAgentSpeechText.cpp`](../Source/AgentWingmanRuntime/Private/AIAgentSpeechText.cpp)입니다.

- **움직임이 먼저**: 큐는 소리를 기다리지 않습니다. 말하는 것은 명령에 대한 대답, 실행 전 거절, 시작하자마자 난 실패뿐이고, 실행 도중의 실패는 글로만 보입니다.
- **읽을 말**: `CP_1`, `1번`은 "일번 거점", `E1`은 "적"으로 바꾸고 뒤의 조사도 맞춥니다("CP_1로" → "일번 거점으로"). 80자가 넘으면 문장 끝에서 줄입니다.
- **나눠 말하기**: 합성기는 문장 전체가 끝나야 소리를 주고 도중에 멈출 수도 없습니다. 그래서 긴 대답은 문장부호나 "~하고" 뒤에서 나눠, 앞 토막을 말하는 동안 다음 토막을 만듭니다. 다음 토막이 실패하면 만들어 둔 데까지만 말합니다.
- **끊기**: `V`를 누르면 마이크를 열기 전에 말을 멈춰 동료의 말이 녹음되지 않게 합니다. 새 명령이 오거나 동료가 쓰러져도 멈춥니다. 끊긴 대답의 소리가 늦게 도착하면 버립니다.
- **이 PC로만**: 음성 입력과 같은 주소 검사를 씁니다. 서버가 꺼져 있거나 3초 안에 답하지 않으면 글로만 답합니다.
- **소리 끄고 켜기**: 재생은 Lyra의 `VoiceChat` 사운드 클래스를 씁니다. 에셋은 읽기만 합니다.
- **측정**: JSONL의 `event="speech"` 줄에 첫 소리까지의 시간, 소리 길이, 토막 사이가 끊긴 시간, 결과를 남깁니다.

2026-12-28 게임 안 측정(적 1명, Ryzen 7 3700X, 합성 스레드 3개, 서버 캐시 끔). 첫 소리는 엔진이 소리를 가져간 때이고, 스피커까지의 지연은 들어 있지 않습니다. 기준은 재기 전에 정했습니다.

| 항목 | 기준 | 6번 잰 중앙값 | 판정 |
|---|---|---|---|
| 정해 둔 명령 → 첫 소리 | 중앙값 0.8초, 최대 1.2초 이하 | 0.63~0.85초(최대 0.87~1.17초) | 5번 충족, 1번 넘음 |
| 긴 대답(약 45자)이 정해짐 → 첫 소리 | 1.5초 이하 | 1.34~1.60초 | 5번 충족, 1번 넘음 |
| 명령 → 이동 시작, 음성을 켰을 때와 껐을 때의 차이 | 50ms 이내 | 1ms 이내 | 충족 |
| 합성하는 동안의 프레임 시간 | 20% 이내로 늘어남 | 21~25% 늘어남(약 21ms → 26ms) | 미달 |
| 합성과 반드시 겹치게 한 음성 인식 | 1.5초 이하 | 1.55~1.65초(겹치지 않으면 1.35~1.44초) | 미달 |

프레임 시간은 소리를 만드는 짧은 동안에만 늘어납니다. 음성 인식은 녹음 파일을 순간에 넣어 일부러 겹치게 한 값입니다. 실제로 말하는 만큼(1.6초) 키를 누르면 그사이 합성이 끝나 1.33~1.47초였습니다. 합성 스레드를 1, 2, 4개로 바꾸거나 우선순위를 낮추고 코어를 나눠도 두 값은 기준 안에 들지 않았습니다. 스레드 1개는 첫 소리가 0.90초로 늦어졌습니다. 긴 대답의 토막 사이가 끊긴 적은 없습니다.

---

### 잡담

명령 낱말이 없는 음성은 명령이 아니라 잡담으로 LLM에 묻습니다. 동료는 농담을 잘하는 전우의 말투로 한두 문장만 답합니다. 글로 친 `AgentWingman.Command`는 전과 같이 명령으로 보냅니다.

- **말과 행동의 분리**: 잡담 요청에는 `submit_plan` 도구를 넣지 않습니다. 그래도 계획이 돌아오면 말만 쓰고 단계는 버립니다. 그래서 잡음이 문장으로 잘못 적혀도 동료는 움직이지 않고, 하던 이동이나 따라다니기도 그대로입니다. 지시문이 아니라 코드로 막습니다.
- **아는 것만**: 월드 컨텍스트(거점, 적, 플레이어까지의 거리)를 함께 주고, 없는 것(체력, 탄약, 실제 날씨)은 모른다고 하게 지시합니다. 목록에 적이 없기만 하면 모델이 "근처에 적이 있다"고 지어내는 일이 있어서, 요청마다 알려진 적이 없는지 있는지를 문장으로도 적습니다. 고친 뒤 실제 Gemini에 10마디를 보냈을 때는 지어내지 않았습니다(2026-12-28). 말투와 내용은 모델이 지시를 따르는 것이라 벗어날 수 있습니다. 고향이나 좋아하는 음식처럼 동료 자신에 대한 질문에는 가볍게 지어내도 되지만, 사람이냐고 물으면 AI라고 답하게 합니다.
- **최근 대화 기억**: LLM은 앞의 말을 기억하지 않으므로, 최근에 주고받은 말 3번을 잡담 요청에 함께 보냅니다. 하나만 두면 음성 인식이 한 번 틀렸을 때 틀린 말만 남아서 3으로 정했습니다. 대답하지 못한 말은 넣지 않고, 게임이 끝나면 지워집니다. 명령에는 넣지 않습니다. 잡담 내용 때문에 동료가 엉뚱하게 움직이는 일을 막기 위해서이고, 그래서 "아까 거기로 가"는 아직 되지 않습니다.
- **지어낸 문장**: 목소리 같은 소리가 없는 녹음과 되풀이되는 글에 더해, 인식기가 자주 지어내는 자막 문장("시청해 주셔서 감사합니다" 등)은 잡담으로도 보내지 않습니다.
- **녹화**: 지시가 달라서 녹화 이름을 `chat_`으로 따로 둡니다. 앞의 말에 따라 답이 달라지므로 기억한 말도 이름에 넣고, 같은 순서로 말할 때만 재생합니다. 명령의 지시문과 저장된 답은 바뀌지 않았습니다.

기본값은 시연용이라 느슨합니다. 조일 때 쓰는 설정(`Config/DefaultAgentWingman.ini`):

| 설정 | 기본값 | 하는 일 |
| --- | --- | --- |
| `bChatEnabled` | `True` | `False`면 명령만 받음 |
| `ChatMinIntervalSeconds` | `0` | 잡담 요청 사이의 최소 간격(초). 명령에는 걸리지 않음 |
| `ChatMaxReplyChars` | `80` | 대답의 최대 글자 수 |
| `ChatMemoryTurns` | `3` | 함께 보낼 최근 대화 수. `0`이면 기억하지 않음 |
| `ChatExtraPrompt` | (빈 값) | 지시 끝에 붙일 말. 주제를 좁힐 때 씀 |

**상용이라면(설계만, 구현하지 않음)**: 플레이어 PC의 설정과 API 키는 고치거나 꺼낼 수 있으므로 위 설정만으로는 부족합니다. 게임은 회사의 중계 서버에만 요청하고, 그 서버가 API 키를 갖고, 사용자별 요청 수와 비용을 제한하고, 들어온 말과 나가는 답을 검사해야 합니다. 이 플러그인에서는 공급자 프로필의 주소를 중계 서버로 바꾸는 것이 시작점입니다.

## 7. 콘솔 명령 · CVar 및 자동화 테스트

### 콘솔 명령 · CVar

| 이름 | 기본값 | 설명 |
|---|---|---|
| `AgentWingman.Command <텍스트>` | - | AI 동료에게 자연어 명령 전달 |
| `AgentWingman.Provider` | `""` (`Gemini`) | 공급자 전환(`Local`, `Gemini`, `Claude`, `OpenAI`, `vLLM`, `Mock`, 빈 값이면 설정 `ActiveProfile`) |
| `AgentWingman.Record` | `0` | `1`이면 HTTP 응답을 `Saved/AgentWingman/Recordings/`에 녹화 |
| `AgentWingman.Replay.Delay` | `0` | `1`이면 Mock 재생 시 녹화 당시 경과 시간 재현 |
| `AgentWingman.Replay.Set` | `""` | 재생할 녹화 묶음(예: `vLLM`). 비우면 기본 폴더 |
| `AgentWingman.Replay.PluginOnly` | `0` | `1`이면 저장 폴더를 건너뛰고 플러그인 녹화만 재생 |
| `AgentWingman.FightWhileMoving` | `1` | `1`이면 이동하면서도 보이는 적을 쏨. `0`이면 이동을 마칠 때까지 쏘지 않음(다음에 시작하는 이동부터) |
| `AgentWingman.Rules` | `1` | `1`이면 `"따라와"`·`"따라다녀"`·`"N번 거점으로 가"`(1~3)·`"여기 지켜"`·`"멈춰"`와 같은 뜻의 영어 명령을 LLM 없이 바로 처리(문장 전체가 맞을 때만) |
| `AgentWingman.AllowCloud` | `0` | `1`이면 원격 호스트(`localhost` 외) HTTP 요청 허용 |
| `AgentWingman.NavRebuild` | `1` | `1`이면 경험 로드 뒤 빈 `ARecastNavMesh` 런타임 재빌드 |
| `AgentWingman.Metrics` | `1` | `1`이면 요청·단계 결과를 JSONL로 기록 |
| `AgentWingman.ShowSource` | `1` | 머리 위에 명령의 출처를 표시 |
| `AgentWingman.Voice.ServerUrl` | `""` | 음성 인식 서버 주소 덮어쓰기. 비우면 설정 `VoiceServerUrl`(`http://127.0.0.1:8178`). 이 PC 주소만 허용 |
| `AgentWingman.Voice.File` | `""` | 마이크 대신 쓸 WAV 파일(시험용, Shipping·Test 빌드에는 없음) |
| `AgentWingman.Voice.Reply` | `-1` | 동료의 음성 대답. `0` 끔, `1` 켬, `-1` 설정 `bReplyVoiceEnabled`(켬)를 따름 |
| `AgentWingman.Voice.ReplyServerUrl` | `""` | 음성 합성 서버 주소 덮어쓰기. 비우면 설정 `ReplyVoiceServerUrl`(`http://127.0.0.1:8179`). 이 PC 주소만 허용 |
| `AgentWingman.Chat <말>` | - | 마이크 없이 잡담을 보냄. 동료는 대답만 함 |
| `AgentWingman.Ping` | - | 서브시스템 로드 여부 확인 |
| `AgentWingman.DumpSchema` | - | `submit_plan` 도구 정의 JSON과 후처리 제거 키 로그 출력 |
| `AgentWingman.Debug.TimeoutOverride` | `0` | 0보다 크면 요청 제한 시간(초) 덮어쓰기(시험용) |
| `AgentWingman.Debug.ModelOverride` | `""` | 비어 있지 않으면 프로필 모델 이름 덮어쓰기(시험용) |
| `AgentWingman.Debug.ShowTargets` | - | 거점(`CP_n`)·동료(`W1`)·적(`E_n`) ID·거리 3D 디버그 표시 토글(Development 전용) |
| `AgentWingman.Debug.Plan <JSON>` | - | LLM 없이 계획을 넣어 큐를 시험(Development 전용) |
| `AgentWingman.Debug.ThrowGrenade <ID>` | - | 대상에게 바로 투척(Development 전용) |
| `AgentWingman.Debug.KillTarget <ID>` | - | 대상 캐릭터 자멸(Development 전용) |
| `AgentWingman.Debug.GrenadePath` | `0` | 검사한 궤적 표시(시험용) |
| `AgentWingman.Debug.KillWingman` | - | 동료 폰 자멸(사망 예외 경로 테스트용, Development 전용) |

### 자동화 테스트

단위 시험 55개와 PIE 시험 101개입니다. PIE 시험은 에디터 전용 모듈 [`AgentWingmanTests`](../Source/AgentWingmanTests/Private/AIAgentPIETests.cpp)가 헤드리스로 게임을 띄워 실제 이동·사격·투척을 하고 로그와 액터 상태로 판정합니다. LLM은 부르지 않습니다. 외부 서버나 모델이 필요한 측정 11개(`AgentWingman.Measure.*`)는 명령줄 인자를 줄 때만 돌고, 평소에는 건너뜁니다.

| 묶음 | 개수 | 검증 내용 |
|---|---:|---|
| `Plan.*` | 4 | 정상 계획, `TextOnly` 분기, 잘못된 JSON·키·타입·범위 거부, 스키마 후처리와 구조체 왕복 |
| `Provider.*` | 3 | 요청 본문과 기능 플래그, 원격 차단·키 누락과 프로필 값, 지시문이 코드의 행동 목록과 맞는지 |
| `Replay.*` | 8 | 시나리오 ID, 녹화/재생 왕복, 고정 녹화 검증, 녹화 없음·취소, 비밀값 저장 차단, 녹화 묶음 선택 |
| `Context.*` | 11 | 컨텍스트 JSON, 대상 검증, 행동별 규칙, 가까운 순 번호, 말하지 않은 시간 빼기, 해시 |
| `Queue.*` | 10 | 순서, 실패 시 중단, 시간 초과, 교체, 늦은 콜백, 지키기, 따라다니기 |
| `Grenade.*` | 3 | 궤적 후보 계산, 사거리·신관 제한, 발사 속도 검사 |
| `Rules.*` / `Metrics.*` / `Status.*` / `Spawn.*` | 11 | 규칙 일치와 불일치, 늦게 온 답 판정, 측정 줄 형식, 상태·출처 글자, 설정 파일 로드 |
| `Voice.*` | 3 | 소리 변환과 WAV, 말소리 검사와 주소 검사, 들은 글 다듬기와 거절 |
| `Speech.*` | 2 | 대답을 읽을 말로 바꾸기와 토막 나누기, 소리 다듬기 |
| `PIE.*` | 101 | 이동·지키기·투척·따라다니기의 성공과 실패, 이동 중 반격, 사망·리스폰, 새 명령으로 교체, 복합 명령 재생, 상태·탄약 표시, 동료 색, 음성 명령과 실패·중단, 음성 대답과 끊기·실패, 자막, 잡담과 제한·기억, 바닐라 경험에 영향 없음 |
