# Run this file from PowerShell. The token lives only in this process and its children.
$ErrorActionPreference = 'Stop'
Push-Location (Split-Path -Parent $PSScriptRoot)
$previousToken = $env:KV_TOKEN
$previousPort = $env:KV_PORT
$server = $null
try {
    $exe = (Resolve-Path 'build/http/kv-server.exe').Path
    $bytes = New-Object byte[] 32
    $rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
    try { $rng.GetBytes($bytes) } finally { $rng.Dispose() }
    $env:KV_TOKEN = [BitConverter]::ToString($bytes).Replace('-', '').ToLowerInvariant()
    $env:KV_PORT = '4080'
    $url = 'http://127.0.0.1:4080'
    $server = Start-Process -FilePath $exe -ArgumentList 'data/http-demo','4080' -NoNewWindow -PassThru -WorkingDirectory (Get-Location).Path
    $headers = @{Authorization = "Bearer $env:KV_TOKEN"}
    $ready = $false
    for ($i=0; $i -lt 30; $i++) {
        Start-Sleep -Milliseconds 200
        if ($server.HasExited) { throw 'Server exited. Check port 4080 and database lock.' }
        if ((Get-NetTCPConnection -LocalAddress 127.0.0.1 -LocalPort 4080 -State Listen -ErrorAction SilentlyContinue).OwningProcess -eq $server.Id) {
            $ready = $true
            break
        }
    }
    if (!$ready) { throw 'Could not verify server listener.' }
    $key = 'customer:' + [guid]::NewGuid().ToString()
    $path = "$url/v1/kv/$key"
    $payload = @{value=@{name='Umesh';city='Pune'}} | ConvertTo-Json -Compress
    Invoke-RestMethod -Uri $path -Method Put -Headers $headers -ContentType 'application/json' -Body $payload
    $row = Invoke-RestMethod -Uri $path -Headers $headers
    if ($row.value.name -ne 'Umesh' -or $row.value.city -ne 'Pune') { throw 'Readback failed' }
    $row | ConvertTo-Json
    Invoke-RestMethod -Uri $path -Method Delete -Headers $headers
    try {
        Invoke-RestMethod -Uri $path -Headers $headers
        throw 'Deleted customer still exists'
    } catch {
        if ([int]$_.Exception.Response.StatusCode -ne 404) { throw }
    }
    Write-Host 'PowerShell API demo passed' -ForegroundColor Green
    if (Get-Command node.exe -ErrorAction SilentlyContinue) {
        $major = [int](node.exe -p "process.versions.node.split('.')[0]")
        if ($major -ge 20) {
            node.exe examples/shop.mjs
            if ($LASTEXITCODE -ne 0) { throw 'Node demo failed' }
        } else { Write-Host 'Optional Node demo skipped (requires Node 20+)' }
    } else { Write-Host 'Optional Node demo skipped (Node not installed on Windows)' }
} finally {
    if ($server -and !$server.HasExited) { $server.Kill(); $server.WaitForExit() }
    $env:KV_TOKEN = $previousToken
    $env:KV_PORT = $previousPort
    Pop-Location
}
