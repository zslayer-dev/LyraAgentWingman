# 설치와 설정

[README로 돌아가기](../README.md) · [설계와 측정 기록](Design.md) · [변경 이력](../CHANGELOG.md)

## 설치

UE 5.8, Lyra Starter Game, Windows C++ 빌드 환경이 필요합니다. 7번까지는 LLM이나 API 키가 없어도 됩니다. 아무 문장이나 자연어로 명령하려면 [Ollama](https://ollama.com/)나 Gemini API 키 등이 필요합니다.

1. 저장소를 Lyra 프로젝트의 `Plugins/GameFeatures/AgentWingman`에 넣습니다. 폴더 이름은 `AgentWingman`이어야 합니다.
2. `LyraEditor`를 Win64 Development로 빌드합니다. `.uproject`는 건드리지 않아도 됩니다.
3. 에디터에서 전용 Experience를 만듭니다. Lyra 에셋을 복제해야 해서 저장소에는 넣지 않았습니다.
   - ShooterCore의 `Experiences/B_LyraShooterGame_ControlPoints`를 복제해 `AgentWingman Content/Experiences`로 옮기고, 이름을 `B_AgentWingman_ControlPoints`로 바꿉니다. 원본은 저장하지 않습니다.
   - Game Features to Enable에 `AgentWingman`, Action Sets에 `LAS_AgentWingman`을 추가하고 저장합니다.
4. Editor Preferences의 Lyra Developer Settings에서 Experience Override를 `B_AgentWingman_ControlPoints`로 지정합니다. 같은 화면에서 봇 수를 0으로 덮어쓰면 확인하기 편합니다.
5. `L_Convolution_Blockout` 맵을 열고 Standalone으로 PIE를 시작합니다.
6. 게임 콘솔에 `AgentWingman.Command 따라와`를 입력합니다. 동료가 플레이어에게 오면 설치가 된 것입니다.
7. 저장된 답으로 복합 명령을 실행해 봅니다. 살아 있는 적이 필요하니 4번 화면에서 봇 수를 1로 바꾸고 PIE를 다시 시작한 뒤, 한 줄씩 입력합니다.

   ```
   AgentWingman.Provider Mock
   ```
   ```
   AgentWingman.Command 적한테 수류탄 던지고 1번 거점으로 가서 지켜
   ```

   수류탄을 던지고 1번 거점으로 가서 지킵니다. 적이 6m보다 가까우면 던지지 않습니다.
8. 다른 문장으로도 명령하려면 아래에서 방식을 하나 골라 설정합니다.

새로 받은 Lyra 5.8 프로젝트에서 1~7번을 확인했습니다(2026-12-29).

## 방식별 설정 방법

방식은 콘솔의 `AgentWingman.Provider <이름>`으로 바꿉니다. API 키는 환경 변수에만 넣고, 넣은 뒤에는 에디터를 다시 켭니다. 외부로 나가는 방식은 실행할 때마다 `AgentWingman.AllowCloud 1`을 입력해야 요청을 보냅니다.

| 방식 | 이름 | 준비 | 외부 전송 |
| --- | --- | --- | --- |
| 저장된 답 재생 | `Mock` | 없음. 저장소에 든 LLM의 답을 그대로 다시 씀 | 없음 |
| Gemini (기본값) | `Gemini` | 환경 변수 `AGENTWINGMAN_GEMINI_KEY` | Google. 무료 등급은 보낸 내용이 제품 개선에 쓰임 |
| Claude | `Claude` | 환경 변수 `AGENTWINGMAN_CLAUDE_KEY` | Anthropic, 유료 |
| GPT | `OpenAI` | 환경 변수 `OPENAI_API_KEY` | OpenAI, 유료 |
| 로컬 Ollama | `Local` | `ollama pull qwen3.5:9b` | 없음 |
| vLLM 서버 | `vLLM` | 서버를 띄우고 `Config/DefaultAgentWingman.ini`의 vLLM 항목에 주소와 모델 입력 | localhost가 아니면 `AllowCloud 1` 필요 |

`Mock`은 저장된 답이 있는 문장에만 답합니다.

vLLM은 도구 호출을 켜고 띄웁니다. 예:

```
vllm serve Qwen/Qwen3.5-4B --enable-auto-tool-choice --tool-call-parser qwen3_coder --default-chat-template-kwargs '{"enable_thinking": false}'
```

서버를 다른 컴퓨터에 둘 때는 vLLM에 API 키를 걸고, 설정의 `ApiKeyEnvVar`에 키를 넣은 환경 변수의 이름을 적습니다. 키 값은 설정 파일에 적지 않습니다.

## 음성으로 명령하기

[whisper.cpp](https://github.com/ggml-org/whisper.cpp)의 `whisper-server`와 한국어를 지원하는 모델이 필요합니다. 시험에는 `ggml-small-q8_0.bin`(264MB)을 CPU로 돌려 썼습니다. 게임을 시작하기 전에 PowerShell에서 서버를 켭니다.

```
Tools\Voice\start_whisper_server.ps1 -Server <whisper-server.exe 경로> -Model <모델 파일 경로>
```

게임에서 `V`를 누른 채 말하고 떼면 화면 아래에 알아들은 문장과 동료의 대답이 두 줄로 나오고 명령이 실행됩니다. 한 번에 10초까지 말할 수 있습니다. 목소리는 이 PC의 서버로만 보내고 파일로 저장하지 않습니다. 서버를 켜지 않아도 글 명령은 그대로 됩니다.

알아들은 글이 정해 둔 명령이 아니면 고른 LLM으로 보냅니다. 거점, 수류탄, 지켜 같은 명령 낱말이 하나도 없으면 잡담으로 보고, 동료는 짧게 대답만 하고 움직이지 않습니다. 최근에 주고받은 말 3번은 기억해서 "거긴 뭐가 맛있어?"처럼 이어서 물을 수 있습니다. 잡담도 LLM 요청을 하나씩 쓰며, `bChatEnabled=False`로 끌 수 있습니다. 키, 낱말, 잡담 설정은 `Config/DefaultAgentWingman.ini`에서 바꿉니다.

## 동료의 대답을 소리로 듣기

[sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx)와 numpy가 설치된 파이썬, 그리고 sherpa-onnx에서 배포하는 Supertonic 3 모델(int8, 129MB)이 필요합니다. 모델은 저장소에 들어 있지 않습니다. 게임을 시작하기 전에 PowerShell에서 서버를 켭니다.

```
Tools\Voice\start_reply_voice_server.ps1 -Python <python.exe 경로> -Model <모델 폴더 경로>
```

서버를 켜지 않으면 대답은 글자로만 나오고 나머지는 그대로 동작합니다. 소리를 끄려면 콘솔에 `AgentWingman.Voice.Reply 0`을 입력합니다. `V`를 누르거나 새 명령을 넣으면 동료는 하던 말을 멈춥니다.

## 그 밖에

`AgentWingman.Debug.ShowTargets`를 입력하면 거점 번호와 거리가 화면에 표시됩니다. 나머지 콘솔 명령은 [설계와 측정 기록](Design.md#7-콘솔-명령--cvar-및-자동화-테스트)에 정리했습니다. 자동화 테스트는 Session Frontend에서 `AgentWingman`으로 찾아 실행하면 됩니다.

## 문제 해결

- **"외부 전송 꺼짐"이 나옴**(로그에는 `CloudBlocked`): 외부 LLM으로 보내기를 허용하지 않은 상태입니다. LLM 없이 해 보려면 `AgentWingman.Provider Mock`을, 외부 LLM을 쓰려면 `AgentWingman.AllowCloud 1`을 입력합니다. `AllowCloud`는 에디터를 켤 때마다 다시 입력해야 합니다.
- **방식을 바꿨는데 그대로임**: 출력 로그에 `Command not recognized`가 있으면 명령이 잘못 입력된 것입니다. 붙여 넣을 때 첫 글자가 빠지지 않았는지 확인합니다.
- **API 키를 넣었는데 없다고 나옴**: 환경 변수를 바꾼 뒤 에디터를 다시 켭니다.
- **"저장된 답 없음"이 나옴**(로그에는 `NoRecording`): `Mock`은 저장된 문장에만 답합니다. 7번의 명령을 글자 그대로 입력합니다.
- **수류탄을 던지지 않음**: 살아 있는 적이 있는지, 적이 6m보다 가깝지 않은지 확인합니다.
- **`V`를 눌러도 명령이 되지 않음**: 음성 인식 서버를 켰는지 확인합니다. 글 명령은 서버 없이도 됩니다.
