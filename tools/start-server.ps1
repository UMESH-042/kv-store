# Run from an extracted Windows kit. Returns the process for later shutdown.
[CmdletBinding()]
param([ValidateRange(1,65535)][int]$Port = 4080)
$ErrorActionPreference = 'Stop'
$exe = Join-Path $PSScriptRoot 'kv-server.exe'
if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw 'Extract the full kit before starting.' }
if ($env:KV_TOKEN) { throw 'Use a fresh PowerShell terminal to avoid replacing an existing KV_TOKEN.' }
$oldPort = $env:KV_PORT
$child = $null
$bytes = New-Object byte[] 32
$rng = [Security.Cryptography.RandomNumberGenerator]::Create()
try { $rng.GetBytes($bytes) } finally { $rng.Dispose() }
$env:KV_TOKEN = [BitConverter]::ToString($bytes).Replace('-', '').ToLowerInvariant()
$env:KV_PORT = "$Port"
try {
    $child = Start-Process -FilePath $exe -WorkingDirectory $PSScriptRoot -ArgumentList 'data/api',"$Port" -NoNewWindow -PassThru
    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 250
        if ($child.HasExited) { throw 'Server exited. Check the port, directory permissions and database lock.' }
        $listener = Get-NetTCPConnection -LocalAddress 127.0.0.1 -LocalPort $Port -State Listen -ErrorAction SilentlyContinue
        if ($listener.OwningProcess -eq $child.Id) {
            Write-Host "Ready at http://127.0.0.1:$Port. Run clients in this terminal."
            return $child
        }
    }
    throw 'Could not verify the local listener.'
} catch {
    if ($child -and !$child.HasExited) { $child.Kill(); $child.WaitForExit() }
    Remove-Item Env:KV_TOKEN -ErrorAction SilentlyContinue
    $env:KV_PORT = $oldPort
    throw
}
