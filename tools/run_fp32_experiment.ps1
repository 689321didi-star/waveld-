param(
    [string]$BuildDir = 'build-windows-fp32-experiment',
    [string]$ResultDir = 'results/fp32-experiment-2026-11-05',
    [ValidateSet('small','large','all','supplement')][string]$Phase = 'all'
)
$ErrorActionPreference = 'Stop'
$experimentBuild = (Resolve-Path -LiteralPath $BuildDir).Path
New-Item -ItemType Directory -Force -Path $ResultDir | Out-Null
$experimentResults = (Resolve-Path -LiteralPath $ResultDir).Path
function Invoke-Experiment([string]$variant,[string]$caseName,[string]$relative,[bool]$snapshots,[bool]$profile) {
    $destination = Join-Path $experimentResults $relative
    $completion = if($profile){'profile.json'}else{'run.json'}
    if(Test-Path -LiteralPath (Join-Path $destination $completion)){Write-Output "Completed: $relative";return}
    $program = Join-Path $experimentBuild "Release/fp32_experiment_$variant.exe"
    $arguments = @('--case',$caseName,'--out',$destination)
    if($snapshots){$arguments += '--snapshots'}
    if($profile){$arguments += '--profile'}
    $telemetry = Join-Path $experimentResults 'telemetry.log'
    "BEGIN $relative $([DateTimeOffset]::Now.ToString('o'))" | Add-Content -LiteralPath $telemetry
    & nvidia-smi --query-gpu=name,temperature.gpu,power.draw,clocks.sm,clocks.mem,pstate --format=csv,noheader 2>&1 | Add-Content -LiteralPath $telemetry
    & $program @arguments 2>&1 | Tee-Object -FilePath (Join-Path $experimentResults ($relative.Replace('/','-')+'.log'))
    if($LASTEXITCODE -ne 0){throw "Experiment failed: $relative exit=$LASTEXITCODE"}
    & nvidia-smi --query-gpu=name,temperature.gpu,power.draw,clocks.sm,clocks.mem,pstate --format=csv,noheader 2>&1 | Add-Content -LiteralPath $telemetry
    "END $relative $([DateTimeOffset]::Now.ToString('o'))" | Add-Content -LiteralPath $telemetry
}
if($Phase -in @('small','all')){
    foreach($caseName in @('ordinary','uniform-free','uniform-closed','layered-free','layered-closed')){
        foreach($variant in @('baseline','fp32')){Invoke-Experiment $variant $caseName "accuracy/$caseName/$variant" $true $false}
    }
}
if($Phase -eq 'supplement'){
    foreach($caseName in @('strong-free','strong-closed')){
        foreach($variant in @('baseline','fp32')){Invoke-Experiment $variant $caseName "accuracy/$caseName/$variant" $true $false}
    }
    for($repeatIndex=1;$repeatIndex -le 3;$repeatIndex++){
        $variants=if($repeatIndex%2){@('baseline','fp32')}else{@('fp32','baseline')}
        foreach($variant in $variants){Invoke-Experiment $variant 'strong-free' "performance/strong-free/repeat-$repeatIndex/$variant" $false $false}
    }
}
if($Phase -in @('large','all')){
    $monitorStamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $gpuMonitor = Start-Process -FilePath (Get-Command nvidia-smi).Source -WindowStyle Hidden -PassThru `
        -ArgumentList @('--query-gpu=timestamp,name,temperature.gpu,power.draw,clocks.sm,clocks.mem,pstate,utilization.gpu','--format=csv,noheader','-l','1') `
        -RedirectStandardOutput (Join-Path $experimentResults "gpu-samples-$monitorStamp.csv") `
        -RedirectStandardError (Join-Path $experimentResults "gpu-monitor-$monitorStamp.stderr")
    try {
    # Full numerical comparison is separate from uninstrumented performance.
    foreach($variant in @('baseline','fp32')){Invoke-Experiment $variant 'reference' "accuracy/reference/$variant" $true $false}
    # Matched homogeneous runs isolate the weak scattered/reflected record.
    foreach($variant in @('fp32','baseline')){Invoke-Experiment $variant 'reference-background' "accuracy/reference-background/$variant" $false $false}
    for($repeatIndex=1;$repeatIndex -le 3;$repeatIndex++){
        $variants = if($repeatIndex%2){@('baseline','fp32')}else{@('fp32','baseline')}
        foreach($variant in $variants){
            Invoke-Experiment $variant 'reference' "performance/repeat-$repeatIndex/$variant" $false $false
            Invoke-Experiment $variant 'reference' "profiles/repeat-$repeatIndex/$variant" $false $true
        }
    }
    } finally {
        if($gpuMonitor -and -not $gpuMonitor.HasExited){Stop-Process -Id $gpuMonitor.Id}
    }
}
