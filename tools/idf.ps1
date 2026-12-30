# NullKey - ESP-IDF 5.5 PowerShell wrapper
# Strips MSYSTEM/MSYS because idf_tools.py refuses to run inside MSYS shells.
$ErrorActionPreference = "Stop"
Remove-Item Env:MSYSTEM -ErrorAction SilentlyContinue
Remove-Item Env:MSYS    -ErrorAction SilentlyContinue

if (-not $env:IDF_PATH)       { $env:IDF_PATH = "C:\Espressif\esp-idf-v5.5" }
if (-not $env:IDF_TOOLS_PATH) { $env:IDF_TOOLS_PATH = Join-Path $env:USERPROFILE ".espressif" }
$env:IDF_PYTHON_ENV_PATH = "$env:IDF_TOOLS_PATH\python_env\idf5.5_py3.13_env"
$env:ESP_ROM_ELF_DIR     = "$env:IDF_TOOLS_PATH\tools\esp-rom-elfs\20241011\"

$origPath = $env:PATH
$env:PATH = (@(
  "$env:IDF_TOOLS_PATH\tools\xtensa-esp-elf\esp-14.2.0_20241119\xtensa-esp-elf\bin",
  "$env:IDF_TOOLS_PATH\tools\riscv32-esp-elf\esp-14.2.0_20241119\riscv32-esp-elf\bin",
  "$env:IDF_TOOLS_PATH\tools\cmake\3.30.2\bin",
  "$env:IDF_TOOLS_PATH\tools\ninja\1.12.1",
  "$env:IDF_TOOLS_PATH\tools\ccache\4.10.2\ccache-4.10.2-windows-x86_64",
  "$env:IDF_TOOLS_PATH\tools\idf-exe\1.0.3"
) -join ";") + ";" + $origPath

$fwDir = Join-Path (Split-Path -Parent $PSScriptRoot) "firmware"
Set-Location $fwDir
& "$env:IDF_PYTHON_ENV_PATH\Scripts\python.exe" "$env:IDF_PATH\tools\idf.py" @args
exit $LASTEXITCODE
