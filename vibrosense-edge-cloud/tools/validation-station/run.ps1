$ErrorActionPreference = 'Stop'

$toolRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $toolRoot

$pythonExecutable = $null
$pythonArgs = @()
$pythonCommand = Get-Command py -ErrorAction SilentlyContinue
if ($pythonCommand) {
    $pythonExecutable = $pythonCommand.Source
    $pythonArgs = @('-3')
}
if (-not $pythonExecutable) {
    $pythonCommand = Get-Command python -ErrorAction SilentlyContinue
    if ($pythonCommand) {
        $pythonExecutable = $pythonCommand.Source
    }
}
if (-not $pythonExecutable) {
    $platformIoPython = Join-Path $env:USERPROFILE '.platformio\penv\Scripts\python.exe'
    if (Test-Path $platformIoPython) {
        $pythonExecutable = $platformIoPython
    }
}
if (-not $pythonExecutable) {
    throw 'Python 3 was not found. Install Python 3.10+ and enable it in PATH.'
}

$runtimePython = $pythonExecutable
$runtimeArgs = $pythonArgs
& $runtimePython @runtimeArgs -c 'import serial' 2>$null
$runtimeHasSerial = ($LASTEXITCODE -eq 0)

if (-not $runtimeHasSerial) {
    $venvPython = Join-Path $toolRoot '.venv\Scripts\python.exe'
    if (-not (Test-Path $venvPython)) {
        & $pythonExecutable @pythonArgs -m venv (Join-Path $toolRoot '.venv')
        if ($LASTEXITCODE -ne 0) {
            throw '创建 Python 虚拟环境失败。'
        }
    }

    & $venvPython -c 'import serial' 2>$null
    $venvHasSerial = ($LASTEXITCODE -eq 0)
    if (-not $venvHasSerial) {
        & $venvPython -m pip install --disable-pip-version-check -r requirements.txt
        if ($LASTEXITCODE -ne 0) {
            throw 'pyserial 安装失败。请联网后重试，或手动安装 pyserial。'
        }
    }
    $runtimePython = $venvPython
    $runtimeArgs = @()
}

Write-Host "Using Python: $runtimePython"
& $runtimePython @runtimeArgs validation_station.py --web --listen-port 8765
