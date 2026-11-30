param(
    [string]$BuildDir = 'build-windows-fp32-experiment',
    [Parameter(Mandatory=$true)][string]$ResultDir
)
$ErrorActionPreference = 'Stop'
# Reuse the existing headless FP32 experiment driver. Only order/radius varies;
# each run writes all parameters and warms a disposable state before timing.
for ($repeat = 0; $repeat -lt 3; ++$repeat) {
    $orders = @(4,8,12)
    for ($index = 0; $index -lt 3; ++$index) {
        $order = $orders[($index + $repeat) % 3]
        $variants = if (($repeat + $index) % 2 -eq 0) { @('baseline','fp32') } else { @('fp32','baseline') }
        foreach ($variant in $variants) {
            $program = Join-Path $BuildDir "Release/fp32_experiment_$variant.exe"
            $directory = Join-Path $ResultDir "repeat-$($repeat+1)/order-$order/$variant"
            foreach ($mode in @('run','profile')) {
                $output = Join-Path $directory $mode
                if (Test-Path (Join-Path $output "$mode.json")) { continue }
                New-Item -ItemType Directory -Path $output -Force | Out-Null
                $arguments = @('--case','layered-free','--spatial-order',"$order",'--out',$output)
                if ($mode -eq 'profile') { $arguments += '--profile' }
                & $program @arguments *> (Join-Path $output 'execution.log')
                if ($LASTEXITCODE -ne 0) { throw "Order experiment failed: $output" }
                Write-Output "Completed repeat $($repeat+1) order $order $variant $mode"
            }
        }
    }
}
