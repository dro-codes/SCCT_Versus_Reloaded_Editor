# Runs a prepared Spark conversion through the editor: builds the .usx, places
# the skeletal meshes and animations of animated props into a .ukx, places
# everything in a new map, reopens it and verifies. It reuses the R6V
# converter's native worker (ImportDriver.exe, ImportWorker.dll), so build
# that first (tools/R6VMapConverter/build.ps1) and pass its Native/bin.
# Animated props need a worker built from this version or later: an older
# one imports nothing for them and the run stops at anim-job.json.
#
# NOT YET RUN AGAINST AN EDITOR: this script mirrors ConversionRunner.cs
# (tools/R6VMapConverter/App) step for step but was written without one.
param(
    [Parameter(Mandatory=$true)][string]$Config,
    [Parameter(Mandatory=$true)][string]$ScctRoot,
    [string]$NativeBin = (Join-Path $PSScriptRoot '../R6VMapConverter/Native/bin'),
    [string]$Python = 'python',
    [int]$TimeoutMinutes = 30,
    [switch]$VisibleEditor
)
$ErrorActionPreference = 'Stop'
$r6v = Join-Path $PSScriptRoot '../R6VMapConverter/Native'
$settings = Get-Content -LiteralPath $Config -Raw | ConvertFrom-Json
$work = [IO.Path]::GetFullPath($settings.work)
$package = $settings.package

# The worker calls engine addresses verified for one editor build only.
$hashes = Get-Content -LiteralPath (Join-Path $r6v 'compatibility.json') -Raw | ConvertFrom-Json
foreach ($property in $hashes.PSObject.Properties) {
    $actual = (Get-FileHash -LiteralPath (Join-Path $ScctRoot "System/$($property.Name)") -Algorithm SHA256).Hash
    if ($actual -ne $property.Value) { throw "Unsupported SCCT editor build: $($property.Name). See tools/R6VMapConverter/Native/compatibility.json." }
}

& $Python -u (Join-Path $PSScriptRoot 'Backend/pipeline.py') convert $Config
if ($LASTEXITCODE) { throw 'Conversion failed; see the output above.' }

$worker = Join-Path $work 'worker'
& powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File (Join-Path $r6v 'PrepareEditor.ps1') -SourceRoot $ScctRoot -WorkerRoot $worker
if ($LASTEXITCODE) { throw 'Could not prepare the isolated editor.' }
$system = Join-Path $worker 'System'
foreach ($name in 'ImportDriver.exe','ImportWorker.dll') { Copy-Item -LiteralPath (Join-Path $NativeBin $name) -Destination $system }
Set-Content -LiteralPath (Join-Path $system 'native_recovery_test.ini') -Value "[test]`nvisible_editor=$([int][bool]$VisibleEditor)" -Encoding ascii

function Invoke-NativeJob([string]$Job) {
    Copy-Item -LiteralPath (Join-Path $work $Job) -Destination (Join-Path $system 'native-job.json') -Force
    $report = Join-Path $system 'native_recovery_report.txt'
    if (Test-Path -LiteralPath $report) { Remove-Item -LiteralPath $report -Force }
    $exe = Join-Path $system 'ChaosTheory_Editor.exe'
    $output = & (Join-Path $system 'ImportDriver.exe') $exe (Join-Path $system 'Reloaded.Editor.dll') (Join-Path $system 'ImportWorker.dll')
    $id = 0
    if (-not [int]::TryParse(("$output").Trim(), [ref]$id)) { throw 'The native worker returned no process ID.' }
    $editor = Get-Process -Id $id
    try {
        $deadline = (Get-Date).AddMinutes($TimeoutMinutes)
        while ($true) {
            $text = ''
            if (Test-Path -LiteralPath $report) {
                $stream = [IO.File]::Open($report, 'Open', 'Read', 'ReadWrite')
                try { $text = (New-Object IO.StreamReader $stream).ReadToEnd() } finally { $stream.Dispose() }
            }
            if ($text -match '(?m)^PASS') { Set-Content -LiteralPath (Join-Path $work "$Job.log") -Value $text; Write-Output "${Job}: native checks passed"; break }
            if ($text -match '(?m)^FAIL' -or $editor.HasExited) { throw "The editor failed during $Job. $text" }
            if ((Get-Date) -gt $deadline) { throw "$Job timed out after $TimeoutMinutes minutes." }
            Start-Sleep -Milliseconds 500
        }
    } finally {
        # Only the isolated process this job started, never a user's editor.
        if (-not $editor.HasExited -and $editor.Path -eq $exe) { $editor.Kill(); $editor.WaitForExit() }
    }
}

Invoke-NativeJob 'build-job.json'
$animated = Test-Path -LiteralPath (Join-Path $work 'anim-job.json')
if ($animated) {
    # A mesh's default animation is linked through an offset the worker learns from a stock mesh that
    # has one, so it is told which stock packages it may open to find such a mesh.
    $job = Get-Content -LiteralPath (Join-Path $work 'anim-job.json') -Raw | ConvertFrom-Json
    $stock = @(Get-ChildItem -LiteralPath (Join-Path $worker 'Packages/Animations') -Filter '*.ukx' -File | Sort-Object Length | ForEach-Object { $_.FullName })
    $job | Add-Member -NotePropertyName probePackages -NotePropertyValue $stock -Force
    Set-Content -LiteralPath (Join-Path $work 'anim-job.json') -Value ($job | ConvertTo-Json -Depth 8) -Encoding ascii
    Invoke-NativeJob 'anim-job.json'
}
Invoke-NativeJob 'map-job.json'
Invoke-NativeJob 'reload-job.json'
& $Python -u (Join-Path $PSScriptRoot 'Backend/verify.py') $Config
if ($LASTEXITCODE) { throw 'Verification failed.' }

$deliver = Join-Path $work 'SCCT Packages'
$null = New-Item -ItemType Directory -Force -Path (Join-Path $deliver 'StaticMeshes'),(Join-Path $deliver 'MapsEd')
Copy-Item -LiteralPath (Join-Path $work "assets/$package.usx") -Destination (Join-Path $deliver 'StaticMeshes')
Copy-Item -LiteralPath (Join-Path $work "$package.sdc") -Destination (Join-Path $deliver 'MapsEd')
if ($animated) {
    $null = New-Item -ItemType Directory -Force -Path (Join-Path $deliver 'Animations')
    Copy-Item -Path (Join-Path $work 'assets/*.ukx') -Destination (Join-Path $deliver 'Animations')
    $check = Get-Content -LiteralPath (Join-Path $work 'validation.json') -Raw | ConvertFrom-Json
    if ($check.skeletalMeshesNotLinked) { Write-Warning $check.action; Write-Warning ($check.skeletalMeshesNotLinked -join ', ') }
}
Write-Output "Done. Copy the contents of '$deliver' into your editing folder's Packages directory and open MapsEd/$package.sdc."
