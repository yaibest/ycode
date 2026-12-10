# Builds ycode for Windows (Release, x64) and packages it:
#   build-release-win\ycode-<version>-windows-x64-setup.exe   the installer (NSIS: packaging\windows\ycode.nsi)
#   build-release-win\ycode-<version>-windows-x64.zip         the same files, to unpack anywhere
# Needs Visual Studio 2017+ (C toolchain), CMake 3.16+ and NSIS 3.08+ (makensis on PATH, or its default folder;
# winget install NSIS.NSIS). Run from any folder:  powershell -ExecutionPolicy Bypass -File tools\package-windows.ps1
#
# Signing (optional): $env:YCODE_SIGN_CERT = the SHA-1 thumbprint of a code signing certificate in the user's store;
# ycode.exe, the uninstaller and the installer are signed with signtool (SHA-256, RFC 3161 timestamp from
# $env:YCODE_SIGN_TIMESTAMP, default DigiCert's). Unsigned installers make SmartScreen warn.
param([string]$Generator = "")
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$B = Join-Path $Root "build-release-win"
$NumVersion = (Select-String -Path (Join-Path $Root "CMakeLists.txt") -Pattern '^project\(ycode VERSION ([0-9.]+)').Matches[0].Groups[1].Value
$Pre = (Select-String -Path (Join-Path $Root "CMakeLists.txt") -Pattern '^set\(YCODE_PRERELEASE "([0-9A-Za-z.-]*)"\)').Matches[0].Groups[1].Value
$Version = if ($Pre) { "$NumVersion-$Pre" } else { $NumVersion }   # as tools/version.sh says it
$Base = "ycode-$Version-windows-x64"

function Run([string]$exe, [string[]]$argv) {
    & $exe @argv
    if ($LASTEXITCODE -ne 0) { throw "$exe failed ($LASTEXITCODE)" }
}

# ---- build ----
$cfg = @("-S", $Root, "-B", $B)
if ($Generator) { $cfg += @("-G", $Generator) }
if (-not $Generator -or $Generator -like "Visual Studio*") { $cfg += @("-A", "x64") } else { $cfg += "-DCMAKE_BUILD_TYPE=Release" }
Run "cmake" $cfg
Run "cmake" @("--build", $B, "--config", "Release", "--parallel", "--target", "ycode")

# ---- stage: exactly what the package holds (the ycode component of packaging\packaging.cmake) ----
$Stage = Join-Path $B "stage"
if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
Run "cmake" @("--install", $B, "--config", "Release", "--component", "ycode", "--prefix", $Stage)

$Sign = $null
if ($env:YCODE_SIGN_CERT) {
    $signtool = (Get-Command signtool.exe -ErrorAction SilentlyContinue).Source
    if (-not $signtool) {
        $signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" -ErrorAction SilentlyContinue |
                    Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
    }
    if (-not $signtool) { throw "YCODE_SIGN_CERT is set but signtool.exe was not found (Windows SDK)" }
    $ts = if ($env:YCODE_SIGN_TIMESTAMP) { $env:YCODE_SIGN_TIMESTAMP } else { "http://timestamp.digicert.com" }
    $Sign = "`"$signtool`" sign /sha1 $($env:YCODE_SIGN_CERT) /fd sha256 /tr $ts /td sha256"
    Run "cmd.exe" @("/c", "$Sign `"$(Join-Path $Stage 'ycode.exe')`"")
}

# ---- the installer's file lists: File lines per folder, then Delete lines and the folders deepest first ----
$utf8 = New-Object System.Text.UTF8Encoding($true)   # makensis reads a BOM'd file as UTF-8
$files = New-Object System.Collections.Generic.List[string]
$unfiles = New-Object System.Collections.Generic.List[string]
$dirs = @("") + (Get-ChildItem -Recurse -Directory $Stage | ForEach-Object { $_.FullName.Substring($Stage.Length + 1) })
foreach ($d in $dirs) {
    $full = if ($d) { Join-Path $Stage $d } else { $Stage }
    $files.Add('SetOutPath "$INSTDIR' + $(if ($d) { "\$d" } else { "" }) + '"')
    foreach ($f in Get-ChildItem -File $full) {
        $rel = if ($d) { "$d\$($f.Name)" } else { $f.Name }
        $files.Add("File `"$($f.FullName)`"")
        $unfiles.Add('Delete "$INSTDIR\' + $rel + '"')
    }
}
$files.Add('SetOutPath "$INSTDIR"')
foreach ($d in ($dirs | Where-Object { $_ } | Sort-Object { $_.Length } -Descending)) { $unfiles.Add('RMDir "$INSTDIR\' + $d + '"') }
$FilesNsh = Join-Path $B "files.nsh"
$UnfilesNsh = Join-Path $B "unfiles.nsh"
[IO.File]::WriteAllLines($FilesNsh, $files, $utf8)
[IO.File]::WriteAllLines($UnfilesNsh, $unfiles, $utf8)

# ---- the installer ----
$makensis = (Get-Command makensis.exe -ErrorAction SilentlyContinue).Source
if (-not $makensis) {
    foreach ($p in @("${env:ProgramFiles(x86)}\NSIS\makensis.exe", "$env:ProgramFiles\NSIS\makensis.exe")) { if (Test-Path $p) { $makensis = $p; break } }
}
if (-not $makensis) { throw "makensis.exe not found: install NSIS 3.08+ (winget install NSIS.NSIS)" }
$Setup = Join-Path $B "$Base-setup.exe"
$nsis = @("/V2", "/DVERSION=$Version", "/DNUMVERSION=$NumVersion", "/DFILES=$FilesNsh", "/DUNFILES=$UnfilesNsh", "/DOUT=$Setup")
if ($Sign) { $nsis += "/DSIGN=$Sign" }
$nsis += (Join-Path $Root "packaging\windows\ycode.nsi")
Run $makensis $nsis
if ($Sign) { Run "cmd.exe" @("/c", "$Sign `"$Setup`"") }

# ---- the zip ----
$Zip = Join-Path $B "$Base.zip"
if (Test-Path $Zip) { Remove-Item -Force $Zip }
Compress-Archive -Path (Join-Path $Stage "*") -DestinationPath $Zip

Write-Host $Setup
Write-Host $Zip
