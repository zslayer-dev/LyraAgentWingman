<#
음성 인식 서버(whisper.cpp의 whisper-server)를 이 PC에서만 받게 켠다. 게임을 시작하기 전에 켜 두고, 끌 때는 이 창에서 Ctrl+C를 누르거나 창을 닫는다.
사용: .\start_whisper_server.ps1 -Server <whisper-server.exe 경로> -Model <모델 .bin 경로> [-Port 8178] [-Threads 8] [-Language ko]
포트를 바꾸면 게임에서도 VoiceServerUrl(DefaultAgentWingman.ini)이나 콘솔 AgentWingman.Voice.ServerUrl을 맞춘다.
#>
param(
    [Parameter(Mandatory)][string]$Server,
    [Parameter(Mandatory)][string]$Model,
    [int]$Port = 8178,
    [int]$Threads = 8,
    [string]$Language = 'ko'
)
$ErrorActionPreference = 'Stop'
foreach ($Path in $Server, $Model) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { throw "File not found: $Path" }
}

$Process = Start-Process -FilePath $Server -NoNewWindow -PassThru -ArgumentList @(
    '-m', "`"$Model`"", '-l', $Language, '-t', $Threads, '-ng', '--host', '127.0.0.1', '--port', $Port)
$null = $Process.Handle
try {
    # 모델을 다 읽을 때까지 기다린다.
    $Ready = $false
    for ($i = 0; $i -lt 300 -and -not $Ready; $i++) {
        if ($Process.HasExited) { throw "whisper-server stopped (code $($Process.ExitCode)). Is port $Port already in use?" }
        try { $Ready = (Invoke-WebRequest "http://127.0.0.1:$Port/health" -UseBasicParsing -TimeoutSec 2).StatusCode -eq 200 } catch { Start-Sleep -Milliseconds 200 }
    }
    if (-not $Ready) { throw 'whisper-server did not get ready in time.' }

    # 첫 인식은 몇 초 걸리므로 무음 1초로 한 번 돌려 둔다.
    $Client = New-Object System.Net.WebClient
    $Wav = New-Object System.IO.MemoryStream
    $Writer = New-Object System.IO.BinaryWriter $Wav
    $Ascii = [Text.Encoding]::ASCII
    $Writer.Write($Ascii.GetBytes('RIFF')); $Writer.Write([int]32036); $Writer.Write($Ascii.GetBytes('WAVEfmt ')); $Writer.Write([int]16)
    $Writer.Write([int16]1); $Writer.Write([int16]1); $Writer.Write([int]16000); $Writer.Write([int]32000); $Writer.Write([int16]2); $Writer.Write([int16]16)
    $Writer.Write($Ascii.GetBytes('data')); $Writer.Write([int]32000); $Writer.Write((New-Object byte[] 32000))
    $Head = $Ascii.GetBytes("--warmup`r`nContent-Disposition: form-data; name=`"audio_ctx`"`r`n`r`n768`r`n--warmup`r`nContent-Disposition: form-data; name=`"file`"; filename=`"a.wav`"`r`nContent-Type: audio/wav`r`n`r`n")
    $Client.Headers['Content-Type'] = 'multipart/form-data; boundary=warmup'
    $null = $Client.UploadData("http://127.0.0.1:$Port/inference", [byte[]]($Head + $Wav.ToArray() + $Ascii.GetBytes("`r`n--warmup--`r`n")))

    Write-Host "Speech server is ready: http://127.0.0.1:$Port (Ctrl+C to stop)" -ForegroundColor Green
    $Process.WaitForExit()
}
finally {
    if (-not $Process.HasExited) { $Process.Kill() }
}
