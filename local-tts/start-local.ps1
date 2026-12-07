$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$config = Join-Path (Split-Path $root) 'ai-gateway/.env'
if (-not (Test-Path $config)) { exit 0 }
if (-not (Get-Content $config | Where-Object { $_ -match '^\s*TTS_PROVIDER\s*=\s*["'']?cosyvoice["'']?\s*$' })) { exit 0 }
function Test-Ready {
    try {
        $result = Invoke-RestMethod 'http://127.0.0.1:9880/health' -TimeoutSec 2
        return ($result.ready -and $result.provider -eq 'cosyvoice')
    } catch { return $false }
}
if (Test-Ready) { exit 0 }
$script = Join-Path $root 'cosy_server.py'
$existing = Get-CimInstance Win32_Process | Where-Object { $_.Name -eq 'python.exe' -and $_.CommandLine -like "*$script*" }
if (-not $existing) {
    Start-Process -FilePath (Join-Path $root 'venv/Scripts/python.exe') -ArgumentList @('-X','utf8','-u',$script) -WorkingDirectory $root -WindowStyle Hidden -RedirectStandardOutput (Join-Path $root 'server.stdout.log') -RedirectStandardError (Join-Path $root 'server.stderr.log') | Out-Null
}
Write-Host 'Loading local voice model...'
$deadline = (Get-Date).AddSeconds(180)
while ((Get-Date) -lt $deadline) {
    if (Test-Ready) { Write-Host 'Local voice ready.'; exit 0 }
    Start-Sleep -Seconds 2
}
Write-Warning 'Local voice did not become ready. Gateway will use fallback voice.'
exit 0
