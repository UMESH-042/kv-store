# Isolated CI process, extracted kit only.
param([string]$Kit)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $Kit
$server = .\start-server.ps1
try {
    $auth = @{Authorization="Bearer $env:KV_TOKEN"}
    $url = "http://127.0.0.1:$env:KV_PORT/v1/stats"
    $stats = Invoke-RestMethod -Uri $url -Headers $auth -TimeoutSec 10
    if ($stats.table_records -ne 0) { throw 'Expected an empty test database' }
} finally {
    if (!$server.HasExited) { $server.Kill(); $server.WaitForExit() }
}
