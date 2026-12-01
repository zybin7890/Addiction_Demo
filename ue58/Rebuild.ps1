param(
    [string]$Editor = 'E:\UE\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
)

$ErrorActionPreference = 'Stop'
$projectDir = $PSScriptRoot.Replace('\', '/')
$projectFile = "$projectDir/OriginalPort.uproject"
$logDir = "$projectDir/Saved/Logs"
if (!(Test-Path -LiteralPath $Editor -PathType Leaf)) { throw "UE5.8 editor missing at $Editor" }
[void][IO.Directory]::CreateDirectory($logDir)

function Invoke-PortEditor([string]$stage, [string[]]$editorArgs) {
    $log = "$logDir/OriginalPort-$stage.log"
    $common = @('"' + $projectFile + '"') + @('-unattended', '-NoSplash', '-NoSound', '-nop4', ('-abslog="' + $log + '"'))
    $process = Start-Process -FilePath $Editor -ArgumentList ($common + $editorArgs) -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -ne 0 -or (Select-String -LiteralPath $log -Pattern 'LogPython: Error:|Traceback \(most recent call last\)' -Quiet)) {
        throw "$stage failed. See $log"
    }
}

Invoke-PortEditor 'Assets' @('-run=pythonscript', '-nullrhi', ('-script="' + $projectDir + '/build_assets.py"'))
& (Join-Path $PSScriptRoot 'Sequencers/QianJunPostParameters/Run.ps1') -Project $projectFile -Editor $Editor
$niagaraFlags = @('-EnablePlugins=OriginalNiagaraAuthoring,CascadeToNiagaraConverter', '-RenderOffscreen', '-d3d12')
Invoke-PortEditor 'Particles' ($niagaraFlags + @('-ExecutePythonScript="' + $projectDir + '/Particles/Native/build_particles.py"'))
Invoke-PortEditor 'ParticleVerification' ($niagaraFlags + @('-ExecutePythonScript="' + $projectDir + '/Particles/Native/verify_native.py"'))
Write-Output 'UE5.8 assets saved, QianJun material parameter playback and native particle samples verified.'
