$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
Get-ChildItem -Path kernel,gui,arch -Filter '*.o' -Recurse -File -ErrorAction SilentlyContinue | Remove-Item -Force
Remove-Item -Force -ErrorAction SilentlyContinue LukaUTE.elf, LukaUTE.iso, LukaUTE-clang.elf
Remove-Item -Recurse -Force -ErrorAction SilentlyContinue build\tests, build\iso_root
Write-Host 'Removed generated object files, kernel ELF, ISO and test outputs.' -ForegroundColor Green
