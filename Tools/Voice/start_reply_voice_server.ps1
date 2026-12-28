<#
동료 음성 대답 서버(Supertonic 3 + sherpa-onnx)를 이 PC에서만 받게 켠다. 게임을 시작하기 전에 켜 두고, 끌 때는 이 창에서 Ctrl+C를 누르거나 창을 닫는다.
사용: .\start_reply_voice_server.ps1 -Python <sherpa-onnx와 numpy가 있는 python.exe> -Model <모델 폴더> [-Port 8179] [-Threads 3] [-Speaker 2] [-RobotPitch 140]
-Speaker 0~4는 여자, 5~9는 남자 목소리. -RobotPitch 0이면 로봇 소리로 바꾸지 않는다.
포트를 바꾸면 게임에서도 ReplyVoiceServerUrl(DefaultAgentWingman.ini)이나 콘솔 AgentWingman.Voice.ReplyServerUrl을 맞춘다.
#>
param(
    [Parameter(Mandatory)][string]$Python,
    [Parameter(Mandatory)][string]$Model,
    [int]$Port = 8179,
    [int]$Threads = 3,
    [ValidateRange(0, 9)][int]$Speaker = 2,
    [ValidateRange(0, 400)][int]$RobotPitch = 140,
    [switch]$NoCache
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Python -PathType Leaf)) { throw "File not found: $Python" }
if (-not (Test-Path -LiteralPath $Model -PathType Container)) { throw "Folder not found: $Model" }

$Options = @('--model', $Model, '--port', $Port, '--threads', $Threads, '--speaker', $Speaker, '--robot-pitch', $RobotPitch)
if ($NoCache) { $Options += '--no-cache' }
& $Python -I (Join-Path $PSScriptRoot 'reply_voice_server.py') @Options
if ($LASTEXITCODE) { throw "The reply voice server stopped (code $LASTEXITCODE). Is port $Port already in use?" }
