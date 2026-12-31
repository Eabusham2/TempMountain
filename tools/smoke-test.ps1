# Runs the real app on real Windows: every start must succeed, sampling must
# keep its speed, and the pictures show what a user would see.
param([string]$Exe, [string]$Out)
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$work = Join-Path ([IO.Path]::GetTempPath()) "tempmountain-test"
Remove-Item $work -Recurse -Force -ErrorAction Ignore
Add-Type -AssemblyName System.Windows.Forms, System.Drawing

function New-Config($name, $text) {
    $dir = Join-Path $work $name
    New-Item -ItemType Directory -Force $dir | Out-Null
    Set-Content (Join-Path $dir 'settings.ini') $text
    $dir
}
function Save-Screen($file) {
    $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $image = New-Object System.Drawing.Bitmap $b.Width, $b.Height
    $g = [System.Drawing.Graphics]::FromImage($image)
    $g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size)
    $image.Save((Join-Path $Out $file))
}

$temp = "[app]`ntheme=dark`n[graph]`nuid=a1`nsensor=cpu.package.temp"
$watt = "[app]`ntheme=light`n[graph]`nuid=a1`nsensor=cpu.package.power"
$cases = @(
    @{ name = 'temperature'; config = $temp; args = '--demo --prefill 40' },
    @{ name = 'wattage';     config = $watt; args = '--demo --prefill 40' },
    @{ name = 'cpu-usage';   config = $temp -replace 'cpu.package.temp', 'win.cpu.load'; args = '' },
    @{ name = 'no-driver';   config = $temp; args = '' }
)
$failed = @()
foreach ($c in $cases) {
    $dir = New-Config $c.name $c.config
    $png = Join-Path $Out "$($c.name).png"
    $p = Start-Process $Exe "--config `"$dir`" --snapshot `"$png`" --seconds 4 $($c.args)" -PassThru
    $null = $p.Handle
    $problem = if (-not $p.WaitForExit(30000)) { $p.Kill(); 'did not finish' }
        elseif ($p.ExitCode -ne 0) { "exit code $($p.ExitCode)" }
        elseif (-not (Test-Path $png) -or (Get-Item $png).Length -lt 5000) { 'no picture' }
    if ($problem) { $failed += "$($c.name): $problem" }
    Write-Host "$($c.name): $(if ($problem) { $problem } else { 'ok' })"
}

# The window as people see it, its settings, and what it costs to run.
$dir = New-Config 'live' "$temp`nkeepData=1"
$p = Start-Process $Exe "--demo --prefill 40 --config `"$dir`"" -PassThru
$null = $p.Handle
Start-Sleep 4
Save-Screen 'window.png'
$p.Refresh(); $before = $p.TotalProcessorTime.TotalSeconds
Start-Sleep 10
$p.Refresh()
$cpu = 100 * ($p.TotalProcessorTime.TotalSeconds - $before) / 10
Write-Host ("Use while drawing and sampling: {0:n1}% of one core, {1:n1} MB private memory" -f $cpu, ($p.PrivateMemorySize64 / 1MB))
$null = $p.CloseMainWindow()
if (-not $p.WaitForExit(10000)) { $p.Kill(); $failed += 'live: did not close' }
elseif ($p.ExitCode -ne 0) { $failed += "live: exit code $($p.ExitCode) on closing" }

$data = Get-Content (Join-Path $dir 'a1.data') -Raw -ErrorAction Ignore
if (-not $data) { $failed += 'live: the data was not kept' }
if (-not (Select-String -Path (Join-Path $dir 'settings.ini') -Pattern '^open=1' -Quiet)) { $failed += 'live: settings were not saved' }

$dir = New-Config 'settings' $temp
$p = Start-Process $Exe "--demo --settings --config `"$dir`"" -PassThru
Start-Sleep 4
Save-Screen 'settings-dark.png'
$p.Kill()
$dir = New-Config 'settings-light' $watt
$p = Start-Process $Exe "--settings --config `"$dir`"" -PassThru
Start-Sleep 6
Save-Screen 'settings-light.png'
$p.Kill()
if ($failed) { throw ($failed -join '; ') }
Write-Host 'All runs passed'
