param([switch]$Verification, [string]$ProjectFile='E:/UE/Project/Addiction_Demo/Migration/OriginalPort/OriginalPort.uproject', [string]$EvidenceDirectory, [string]$EndObserver, [switch]$SourceHDR, [switch]$ObserveTLAS, [string]$FukaStageDirectory, [switch]$DisplayBacked, [string]$HDRSurfaceDirectory)
$ErrorActionPreference='Stop'
$editor='E:/UE/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe'
$project=Get-Item -LiteralPath $ProjectFile
$map='/Game/OriginalPort/Stage/Level_MMD/Level_MMD'
$argsList=@(('"{0}"' -f $project.FullName),$map,'-game','-d3d12','-windowed','-ForceRes','-ResX=3840','-ResY=2160','-nosplash','-nop4')
if($SourceHDR){$argsList+=@('-hdr','-OriginalHDRExtreme')}
if(!$Verification){
    $program=Start-Process -FilePath $editor -PassThru -ArgumentList $argsList
    Write-Output "Level_MMD PID $($program.Id)"
    exit 0
}
if(!$EvidenceDirectory){$EvidenceDirectory=Join-Path $project.Directory 'Saved/CMD002-Run'}
$out=[IO.Directory]::CreateDirectory($EvidenceDirectory).FullName
$pics=Join-Path $project.Directory $(if($SourceHDR){'Saved/CMD003-HDR'}else{'Saved/CMD002-D3D12'})
$log=Join-Path $out 'LevelMMD-D3D12.log'
if(Test-Path -LiteralPath $log){throw 'Use a new evidence directory for each verification run.'}
$argsList+=@('-OriginalCaptureTest','-unattended',('-abslog="{0}"' -f $log))
if(!$DisplayBacked){$argsList+='-RenderOffscreen'}
if($EndObserver){
    $plugin=(Get-Item -LiteralPath $EndObserver).FullName
    $argsList+=@(('-PLUGIN="{0}"' -f $plugin),'-EnablePlugins=OriginalEndObserver','-OriginalEndProbe')
}
if($ObserveTLAS){
    if(!$EndObserver){throw 'Provide the TLAS-enabled end observer plugin.'}
    $argsList+='-OriginalTLASProbe'
}
if($FukaStageDirectory){
    $fuka=[IO.Directory]::CreateDirectory($FukaStageDirectory).FullName
    $argsList+=@('-FukaSurfaceTimes=28.30,34.40,51.96,193.05',('-FukaSurfaceDir="{0}"' -f $fuka))
}
if($HDRSurfaceDirectory){
    $surface=[IO.Directory]::CreateDirectory($HDRSurfaceDirectory).FullName
    $argsList+=@('-OriginalHDRObserveTimes=28.30,34.40,51.96,193.05',('-OriginalHDRObserveDir="{0}"' -f $surface))
}
$start=[DateTime]::UtcNow
$program=Start-Process -FilePath $editor -WindowStyle Hidden -PassThru -ArgumentList $argsList
$processInfo=[ordered]@{pid=$program.Id;utcBegin=$start.ToString('o');executable=$editor;arguments=$argsList}
$processInfo | ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath (Join-Path $out 'process.json')
if(!$program.WaitForExit(480000)){
    $running=Get-CimInstance Win32_Process -Filter "ProcessId=$($program.Id)"
    if($running -and $running.ExecutablePath -eq (Get-Item -LiteralPath $editor).FullName -and $running.CommandLine.Contains($project.FullName) -and $running.CommandLine.Contains('OriginalCaptureTest')){
        $program.Kill()
        $null=$program.WaitForExit(5000)
    }
    throw "Stage playback exceeded eight minutes; see $log"
}
$processInfo.utcExit=[DateTime]::UtcNow.ToString('o')
$processInfo.exitCode=$program.ExitCode
$processInfo | ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath (Join-Path $out 'process.json')
if($program.ExitCode){throw "UE exited $($program.ExitCode); see $log"}
$sample=@(Select-String -LiteralPath $log -SimpleMatch 'LogOriginalPerformance: Display: Sample ')
if($sample.Count -ne 4){throw "Only $($sample.Count) requested frame(s) were recorded."}
if(!(Select-String -LiteralPath $log -SimpleMatch 'Playback reached source end')){throw 'The four images exist but the original sequence did not reach its endpoint.'}
for($i=0; $i -lt 4; $i++){
    $fresh=@(Get-ChildItem -LiteralPath $pics -File | Where-Object {
        $_.BaseName -eq "LevelMMD-$i" -and $_.Extension -in '.exr','.png' -and $_.LastWriteTimeUtc -ge $start -and $_.Length
    })
    if($fresh.Count -ne 1){throw "Expected one fresh screenshot for window $i, found $($fresh.Count)."}
    Copy-Item -LiteralPath $fresh[0].FullName -Destination $out
}
$sample|ForEach-Object {$_.Line}
