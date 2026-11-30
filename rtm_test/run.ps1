param([string]$OutputDirectory = "$PSScriptRoot\results", [string]$Python = 'python')
$ErrorActionPreference = 'Stop'
cmake -S $PSScriptRoot -B "$PSScriptRoot\build" -G 'Visual Studio 17 2022' -A x64 -T 'cuda=C:/Program Files/NVIDIA GPU Computing Toolkit/CUDA/v12.8'
if ($LASTEXITCODE) { throw 'CMake configure failed' }
cmake --build "$PSScriptRoot\build" --config Release -j 8
if ($LASTEXITCODE) { throw 'Build failed' }
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Use a new output directory; existing results are preserved' }
& "$PSScriptRoot\build\Release\rtm_three_layer.exe" $OutputDirectory 2>&1 | Tee-Object -FilePath "$OutputDirectory.run.log"
if ($LASTEXITCODE) { throw 'RTM failed; inspect run log' }
& $Python -B -X utf8 "$PSScriptRoot\plot_results.py" $OutputDirectory
if ($LASTEXITCODE) { throw 'Plotting failed; numerical outputs are retained' }
& $Python -B -X utf8 "$PSScriptRoot\validate_results.py" $OutputDirectory
if ($LASTEXITCODE) { throw 'Saved-data validation failed' }
