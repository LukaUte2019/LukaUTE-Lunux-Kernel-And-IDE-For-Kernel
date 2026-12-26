[CmdletBinding()]
param(
    [switch]$SkipISO,
    [switch]$RunTests,
    [string]$HostCC = 'gcc'
)

$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot

function Resolve-Tool([string]$Name, [string]$Purpose) {
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if (-not $cmd) {
        throw "Missing tool '$Name' ($Purpose). See README-WINDOWS.md for Windows setup."
    }
    return $cmd.Source
}

function Invoke-Checked([string]$Tool, [string[]]$Arguments, [string]$Label) {
    Write-Host "`n==> $Label" -ForegroundColor Cyan
    & $Tool @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Label failed with exit code $LASTEXITCODE"
    }
}

$clang  = Resolve-Tool 'clang.exe' 'LLVM/Clang cross compiler'
$lld    = Resolve-Tool 'ld.lld.exe' 'LLVM LLD linker'
$python = Resolve-Tool 'python.exe' 'Python 3'
$tar    = Resolve-Tool 'tar.exe' 'Windows tar (included with Windows 10/11)'

$commonFlags = @(
    '--target=x86_64-unknown-elf', '-std=gnu11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-fno-pie',
    '-m64', '-mno-red-zone', '-mcmodel=kernel',
    '-fno-asynchronous-unwind-tables', '-fno-unwind-tables', '-Iinclude',
    '-mno-mmx', '-mno-sse', '-mno-sse2', '-mno-avx'
)

New-Item -ItemType Directory -Force -Path 'build', 'build\tests' | Out-Null

# Assemble built-in LukaUTE bytecode applications and embed them into the VFS.
$lnxPrograms = @('hello', 'calculator', 'paint', 'terminal')
foreach ($name in $lnxPrograms) {
    Invoke-Checked $python @("tools/lnxasm.py", "programs/$name.lna", "programs/$name.lnx") "Assemble $name.lnx"
}
Invoke-Checked $python @('tools/lnxbin2header.py', 'programs/hello.lnx', 'include/hello_lnx.h') 'Generate hello VFS header'
Invoke-Checked $python @('tools/lnxbin2header.py', 'programs/calculator.lnx', 'include/calculator_lnx.h', 'calculator') 'Generate calculator VFS header'
Invoke-Checked $python @('tools/lnxbin2header.py', 'programs/paint.lnx', 'include/paint_lnx.h', 'paint') 'Generate paint VFS header'
Invoke-Checked $python @('tools/lnxbin2header.py', 'programs/terminal.lnx', 'include/terminal_lnx.h', 'terminal') 'Generate terminal VFS header'

# Build the small static Linux ELF guest demo with Windows-hosted Clang/LLD.
Invoke-Checked $clang @('--target=x86_64-unknown-elf', '-c', 'programs/linux-hello.S', '-o', 'build/linux-hello.o') 'Assemble Linux ELF guest demo'
Invoke-Checked $lld @('-m', 'elf_x86_64', '-nostdlib', '-static', '-z', 'max-page-size=0x1000', '-Ttext', '0x400000', '--section-start=.rodata=0x401000', '-e', '_start', '-o', 'programs/linux-hello.elf', 'build/linux-hello.o') 'Link Linux ELF guest demo'

# Create the PE32 and PE32+ test programs using Python generators.
$demoGenerators = @(
    [pscustomobject]@{ Script = 'tools/make_win64_console_demo.py'; Output = 'programs/windows-hello.exe' },
    [pscustomobject]@{ Script = 'tools/make_win32_console_demo.py'; Output = 'programs/windows-hello-x86.exe' },
    [pscustomobject]@{ Script = 'tools/make_win64_gui_demo.py'; Output = 'programs/windows-gui-x64.exe' },
    [pscustomobject]@{ Script = 'tools/make_win32_gui_demo.py'; Output = 'programs/windows-gui-x86.exe' },
    [pscustomobject]@{ Script = 'tools/make_win32_console_io_demo.py'; Output = 'programs/windows-console-io-x86.exe' },
    [pscustomobject]@{ Script = 'tools/make_win64_console_io_demo.py'; Output = 'programs/windows-console-io-x64.exe' }
)
foreach ($generator in $demoGenerators) {
    $generatorArgs = @($generator.Script, $generator.Output)
    Invoke-Checked $python $generatorArgs "Generate $($generator.Output)"
}

$sources = @(
    'kernel/main.c', 'kernel/arch.c', 'kernel/runtime.c', 'kernel/elf.c', 'kernel/pe.c',
    'kernel/win32_gui.c', 'kernel/dell_touchpad.c', 'kernel/dell_touchpad_hid.c',
    'kernel/dell_touchpad_input.c', 'kernel/intel_lpss_i2c.c', 'kernel/memory.c',
    'kernel/serial.c', 'kernel/xhci.c', 'kernel/usb_hid.c', 'kernel/input.c',
    'kernel/keyboard_ps2.c', 'kernel/usb_msc.c', 'kernel/block.c',
    'kernel/fat32.c', 'kernel/ntfs.c', 'kernel/pci.c', 'kernel/framebuffer.c',
    'kernel/mouse_ps2.c', 'gui/cursor.c', 'gui/file_manager.c', 'gui/desktop.c',
    'gui/window.c', 'gui/taskbar.c', 'kernel/vfs.c', 'kernel/lnx.c',
    'kernel/binfmt.c', 'kernel/exec.c', 'kernel/terminal.c'
)

$objects = @()
foreach ($source in $sources) {
    $object = [System.IO.Path]::ChangeExtension($source, '.o').Replace('\', '/')
    $sourceFlags = $commonFlags
    if ($source -eq 'kernel/runtime.c') { $sourceFlags = $commonFlags + @('-fno-builtin') }
    Invoke-Checked $clang ($sourceFlags + @('-c', $source, '-o', $object)) "Compile $source"
    $objects += $object
}
$entryObject = 'arch/x86_64/entry.o'
Invoke-Checked $clang @('--target=x86_64-unknown-elf', '-m64', '-ffreestanding', '-fno-pic', '-fno-pie', '-c', 'arch/x86_64/entry.S', '-o', $entryObject) 'Assemble x86-64 entry code'
$objects += $entryObject

$linkArgs = @(
    '-z', 'max-page-size=0x1000', '-T', 'linker.ld',
    '-o', 'LukaUTE.elf'
) + $objects
Invoke-Checked $lld $linkArgs 'Link LukaUTE.elf'

if ($RunTests) {
    & (Join-Path $PSScriptRoot 'test.ps1') -HostCC $HostCC
}

if (-not $SkipISO) {
    $archive = 'build/limine-binary.tar.gz'
    if (-not (Test-Path $archive)) { throw "Missing bundled Limine archive: $archive" }
    $limineRoot = 'build/limine'
    $limineTool = 'build/limine/limine-binary/limine-tool-windows-x86/limine.exe'
    if (-not (Test-Path $limineTool)) {
        New-Item -ItemType Directory -Force -Path $limineRoot | Out-Null
        Invoke-Checked $tar @('-xzf', $archive, '-C', $limineRoot) 'Extract bundled Limine Windows tools'
    }
    if (-not (Test-Path $limineTool)) { throw "Bundled Windows Limine utility not found: $limineTool" }
    $xorriso = Resolve-Tool 'xorriso.exe' 'MSYS2 xorriso package (add C:\msys64\usr\bin to PATH)'

    $isoRoot = 'build/iso_root'
    if (Test-Path $isoRoot) { Remove-Item -LiteralPath $isoRoot -Recurse -Force }
    New-Item -ItemType Directory -Force -Path (Join-Path $isoRoot 'boot') | Out-Null
    Copy-Item 'LukaUTE.elf' (Join-Path $isoRoot 'boot/LukaUTE.elf') -Force
    $isoPrograms = @(
        'hello.lnx', 'calculator.lnx', 'paint.lnx', 'terminal.lnx',
        'linux-hello.elf', 'windows-hello.exe', 'windows-hello-x86.exe',
        'windows-gui-x64.exe', 'windows-gui-x86.exe',
        'windows-console-io-x86.exe', 'windows-console-io-x64.exe'
    )
    foreach ($program in $isoPrograms) {
        Copy-Item (Join-Path 'programs' $program) (Join-Path (Join-Path $isoRoot 'boot') $program) -Force
    }
    Copy-Item 'boot/limine.conf' (Join-Path $isoRoot 'boot/limine.conf') -Force
    Copy-Item 'build/limine/limine-binary/limine-bios.sys' (Join-Path $isoRoot 'limine-bios.sys') -Force
    Copy-Item 'build/limine/limine-binary/limine-bios-cd.bin' (Join-Path $isoRoot 'limine-bios-cd.bin') -Force
    Copy-Item 'build/limine/limine-binary/limine-uefi-cd.bin' (Join-Path $isoRoot 'limine-uefi-cd.bin') -Force

    # Relative forward-slash paths work with the MSYS2 xorriso executable
    # even when the Windows project directory contains spaces.
$isoArgs = @(
    '-as', 'mkisofs', '-R', '-r', '-J',
    '-b', 'limine-bios-cd.bin', '-no-emul-boot', '-boot-load-size', '4',
    '-boot-info-table',
    '--efi-boot', 'limine-uefi-cd.bin',
    '-o', 'LukaUTE.iso', 'build/iso_root'
)
    Invoke-Checked $xorriso $isoArgs 'Create BIOS/UEFI hybrid LukaUTE.iso'
     Write-Host "`nCreated: $((Join-Path $PSScriptRoot 'LukaUTE.iso'))" -ForegroundColor Green
} else {
    Write-Host "`nISO creation skipped. Kernel: LukaUTE.elf" -ForegroundColor Yellow
}

Write-Host "`nLukaUTE Windows-host build completed successfully." -ForegroundColor Green
