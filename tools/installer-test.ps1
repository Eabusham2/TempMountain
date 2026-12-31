# Installs, upgrades over a running copy, and uninstalls, on this machine.
param([string]$Setup)
$ErrorActionPreference = 'Stop'
$Setup = (Resolve-Path $Setup).Path
$exe = Join-Path $env:ProgramFiles 'TempMountain\TempMountain.exe'
$link = Join-Path ([Environment]::GetFolderPath('CommonPrograms')) 'TempMountain.lnk'
$work = Join-Path ([IO.Path]::GetTempPath()) 'tempmountain-installer-test'
Remove-Item $work -Recurse -Force -ErrorAction Ignore
New-Item -ItemType Directory $work | Out-Null

function Get-Entry {
    Get-ItemProperty 'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*' |
        Where-Object { $_.PSObject.Properties['DisplayName'] -and $_.DisplayName -like 'TempMountain*' }
}
function Invoke-Silently($file, $what) {
    $p = Start-Process $file '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-' -PassThru
    $null = $p.Handle
    if (-not $p.WaitForExit(90000)) { $p.Kill(); throw "${what}: did not finish" }
    if ($p.ExitCode -ne 0) { throw "${what}: exit code $($p.ExitCode)" }
}

Invoke-Silently $Setup 'install'
if (-not (Test-Path $exe)) { throw 'install: the app is missing' }
if ((New-Object -ComObject WScript.Shell).CreateShortcut($link).TargetPath -ne $exe) { throw 'install: wrong or no Start menu shortcut' }
$entry = @(Get-Entry)
if ($entry.Count -ne 1) { throw "install: $($entry.Count) entries in installed apps" }
Write-Host "Installed $($entry[0].DisplayName), key $($entry[0].PSChildName)"

$settings = Join-Path $work 'config'
New-Item -ItemType Directory $settings | Out-Null
Set-Content "$settings\settings.ini" "[graph]`nuid=a1`nsensor=cpu.package.temp`nkeepData=1"
$app = Start-Process $exe "--demo --config `"$settings`"" -PassThru
$null = $app.Handle
Start-Sleep 4
Invoke-Silently $Setup 'upgrade'
if (-not $app.WaitForExit(5000)) { throw 'upgrade: the open app was not closed' }
if (-not (Test-Path "$settings\a1.data")) { throw 'upgrade: the open app did not save its data' }
if (@(Get-Entry).Count -ne 1) { throw 'upgrade: more than one entry in installed apps' }
Write-Host "Upgraded over a running copy, which closed with exit code $($app.ExitCode) and kept its data"

$app = Start-Process $exe "--demo --config `"$settings`"" -PassThru
Start-Sleep 3
Invoke-Silently ($entry[0].UninstallString.Trim('"')) 'uninstall'
for ($i = 0; $i -lt 20 -and (Test-Path $exe); $i++) { Start-Sleep -Milliseconds 500 }
if ((Test-Path $exe) -or (Test-Path $link) -or @(Get-Entry).Count) { throw 'uninstall: something was left behind' }
Write-Host 'Uninstalled cleanly'
