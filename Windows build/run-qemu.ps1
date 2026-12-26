
[CmdletBinding()]
param(
    [string]$Iso = '',
    [string]$UsbImage = '',
    [int]$MemoryMB = 512,
    [switch]$NoUsbStorage,
    [switch]$NoUsbInput
)

$ErrorActionPreference = 'Stop'

# Determine the directory containing this script.
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path

# Default ISO path.
if ([string]::IsNullOrWhiteSpace($Iso)) {
    $Iso = Join-Path $ScriptDir 'LukaUTE.iso'
}

# Default optional USB image.
if ([string]::IsNullOrWhiteSpace($UsbImage)) {
    $UsbImage = Join-Path $HOME 'Downloads\usb.img'
}

# Find QEMU.
$qemuCmd = Get-Command 'qemu-system-x86_64.exe' -ErrorAction SilentlyContinue

if (-not $qemuCmd) {
    $possiblePaths = @(
        'C:\Program Files\qemu\qemu-system-x86_64.exe',
        'C:\Program Files\QEMU\qemu-system-x86_64.exe',
        'C:\msys64\ucrt64\bin\qemu-system-x86_64.exe'
    )

    foreach ($path in $possiblePaths) {
        if (Test-Path $path) {
            $qemuCmd = Get-Item $path
            break
        }
    }
}

if (-not $qemuCmd) {
    throw 'QEMU not found. Install QEMU and add its directory to PATH.'
}

# Verify ISO.
if (-not (Test-Path $Iso)) {
    throw "LukaUTE ISO not found: $Iso. Build it first."
}

# QEMU arguments.
$qemuArgs = @(
    '-machine', 'q35',
    '-m', "${MemoryMB}M",
    '-cdrom', $Iso,
    '-boot', 'order=d',
    '-device', 'qemu-xhci,id=xhci'
)

# USB keyboard and mouse.
if (-not $NoUsbInput) {
    $qemuArgs += @(
        '-device', 'usb-kbd,bus=xhci.0',
        '-device', 'usb-mouse,bus=xhci.0'
    )
}

# Optional USB storage.
if (-not $NoUsbStorage -and (Test-Path $UsbImage)) {
    $qemuArgs += @(
        '-drive', "if=none,id=usbdisk,format=raw,file=$UsbImage",
        '-device', 'usb-storage,drive=usbdisk,bus=xhci.0'
    )
}
elseif (-not $NoUsbStorage) {
    Write-Warning "USB image not found: $UsbImage"
    Write-Warning 'Starting without USB storage.'
}

# Serial output and QEMU monitor settings.
$qemuArgs += @(
    '-serial', 'stdio',
    '-monitor', 'none',
    '-no-reboot',
    '-no-shutdown'
)

Write-Host ''
Write-Host 'Starting LukaUTE in QEMU...' -ForegroundColor Green
Write-Host "ISO: $Iso"
Write-Host "Memory: $MemoryMB MB"
Write-Host "QEMU: $($qemuCmd.Source)"
Write-Host ''

# Launch QEMU.
& $qemuCmd.Source @qemuArgs

exit $LASTEXITCODE
