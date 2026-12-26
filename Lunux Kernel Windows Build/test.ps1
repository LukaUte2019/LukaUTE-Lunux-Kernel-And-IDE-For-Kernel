[CmdletBinding()]
param([string]$HostCC = 'gcc')
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
$cc = Get-Command $HostCC -ErrorAction SilentlyContinue
if (-not $cc) { throw "Host test compiler '$HostCC' not found. Install MSYS2 UCRT64 GCC and add C:\msys64\ucrt64\bin to PATH." }
$pythonCmd = Get-Command 'python.exe' -ErrorAction SilentlyContinue
if (-not $pythonCmd) { throw 'python.exe not found in PATH.' }
$python = $pythonCmd.Source
$compiler = $cc.Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null

function Run-HostTest([string]$Name, [string[]]$Sources, [string[]]$ExtraArgs = @()) {
    $out = Join-Path $PSScriptRoot ("build/tests/$Name.exe")
    Write-Host "`n==> Compile $Name" -ForegroundColor Cyan
    & $compiler -std=c11 -O2 -Wall -Wextra -Iinclude @Sources @ExtraArgs -o $out
    if ($LASTEXITCODE -ne 0) { throw "Compile failed: $Name" }
    Write-Host "==> Run $Name" -ForegroundColor Cyan
    & $out
    if ($LASTEXITCODE -ne 0) { throw "Test failed: $Name (exit $LASTEXITCODE)" }
}
function Run-PythonTest([string]$Script, [string[]]$ExtraArguments = @()) {
    Write-Host "`n==> $Script" -ForegroundColor Cyan
    & $python $Script @ExtraArguments
    if ($LASTEXITCODE -ne 0) { throw "Python test failed: $Script" }
}

Run-HostTest 'fat32-host-test' @('tests/fat32_host_test.c','kernel/fat32.c','kernel/block.c')
Run-HostTest 'block-gpt-host-test' @('tests/block_gpt_host_test.c','kernel/block.c')
Run-HostTest 'ntfs-host-test' @('tests/ntfs_host_test.c','kernel/ntfs.c','kernel/block.c')
& (Join-Path $PSScriptRoot 'build/tests/ntfs-host-test.exe') 'dirty'
if ($LASTEXITCODE -ne 0) { throw 'NTFS dirty-volume test failed.' }
Run-HostTest 'input-host-test' @('tests/input_host_test.c','kernel/input.c')
Run-HostTest 'binfmt-host-test' @('tests/binfmt_host_test.c','kernel/binfmt.c')
Run-HostTest 'elf-loader-host-test' @('tests/elf_loader_host_test.c','kernel/elf.c')
Run-HostTest 'pe-loader-host-test' @('tests/pe_loader_host_test.c','kernel/pe.c','kernel/win32_gui.c','kernel/block.c')
Run-HostTest 'ps2-mouse-host-test' @('tests/ps2_mouse_host_test.c')
Run-HostTest 'ps2-keyboard-host-test' @('tests/ps2_keyboard_host_test.c')
Run-PythonTest 'tests/terminal_lnx_test.py'
Run-HostTest 'window-terminal-host-test' @('tests/window_terminal_host_test.c','gui/window.c')
Run-HostTest 'terminal-shell-host-test' @('tests/terminal_shell_host_test.c','kernel/terminal.c')
Run-PythonTest 'tests/win32_pe32_gui_iat_test.py'
Run-PythonTest 'tests/win32_console_demo_test.py'
Run-HostTest 'dell-touchpad-host-test' @('tests/dell_touchpad_host_test.c','kernel/dell_touchpad.c')
Run-HostTest 'framebuffer-multi-output-host-test' @('tests/framebuffer_multi_output_host_test.c','kernel/framebuffer.c')
& (Join-Path $PSScriptRoot 'build/tests/framebuffer-multi-output-host-test.exe') 'backbuffer'
if ($LASTEXITCODE -ne 0) { throw 'Framebuffer backbuffer test failed.' }
Run-PythonTest 'tests/lpss_i2c_navigation_source_test.py'
Write-Host "`nAll LukaUTE host tests passed." -ForegroundColor Green
