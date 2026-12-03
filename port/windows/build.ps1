# Builds mkgp2-gfx.exe, mkgp2-launcher.exe and mkgp2-hires.exe on Windows
# itself: no WSL and no docker. See docs/port/build.md, "Building on Windows
# without WSL".
#
#   .\port\windows\build.ps1                    # this clone as it is, into build\pc-gfx-win\dist
#   .\port\windows\build.ps1 -Dest D:\mkgp2     # another output folder
#   .\port\windows\build.ps1 -Only launcher     # just the settings program (or: hires)
#
# Needs Git and Python 3.8 or later on PATH. Everything else (clang 18,
# GCC's MinGW-w64 runtime, GNU ld, CMake, Ninja) comes in one archive that
# is unpacked into build\toolchain of this clone on the first run; nothing is
# installed and nothing outside the clone changes. -Toolchain (or the
# variable MKGP2PC_TOOLCHAIN) names an already unpacked "mingw32" folder of
# the same archive instead.
param(
  [string]$Dest = '',
  [ValidateSet('', 'launcher', 'hires')][string]$Only = '',
  [string]$Toolchain = $env:MKGP2PC_TOOLCHAIN,
  [switch]$KeepArchive
)
$ErrorActionPreference = 'Stop'

# The versions of the container (port/docker/Dockerfile, Ubuntu 24.04):
# clang 18.1.3, GCC 13, mingw-w64 11.0.1 with msvcrt. The scripts rewrite
# clang's LLVM IR as text, so the clang version is part of the build.
$TcName = 'winlibs-i686-posix-dwarf-gcc-13.2.0-llvm-18.1.3-mingw-w64msvcrt-11.0.1-r7'
$TcUrl = "https://github.com/brechtsanders/winlibs_mingw/releases/download/13.2.0posix-18.1.3-11.0.1-msvcrt-r7/$TcName.zip"
$TcSha256 = 'e8844c4fb52b0599a81deca81271082086598cc3999412ade06545f89088a5db'

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if ($repo -match '\s') { throw "the path of the clone has a space in it, which the build scripts do not handle: $repo" }

function Find-Python {
  # (the "python" of a fresh Windows is a stub that opens the Store)
  foreach ($cand in @(@('py', '-3'), @('python'), @('python3'))) {
    $exe = Get-Command $cand[0] -ErrorAction SilentlyContinue
    if (-not $exe) { continue }
    $rest = @($cand | Select-Object -Skip 1)
    try {
      $out = & $exe.Source @rest -c "import sys; print(sys.executable if sys.version_info >= (3, 8) else '')" 2>$null
      if ($LASTEXITCODE -eq 0 -and $out) { return ($out | Select-Object -First 1).Trim() }
    } catch { }
  }
  throw 'Python 3.8 or later was not found on PATH (python.org installer, or "winget install Python.Python.3.12")'
}

function Get-Toolchain {
  $dir = Join-Path $repo 'build\toolchain'
  $root = Join-Path $dir 'winlibs-gcc13.2.0-llvm18.1.3-r7'
  $stamp = Join-Path $root 'unpacked.txt'
  if (Test-Path $stamp) { return (Join-Path $root 'mingw32') }
  New-Item -ItemType Directory -Force $dir | Out-Null
  $zip = Join-Path $dir "$TcName.zip"
  $have = (Test-Path $zip) -and ((Get-FileHash $zip -Algorithm SHA256).Hash -eq $TcSha256)
  if (-not $have) {
    Write-Host "downloading the toolchain (about 330 MB): $TcUrl"
    $curl = Get-Command curl.exe -ErrorAction SilentlyContinue
    if ($curl) {
      & $curl.Source -L --fail --retry 3 -o $zip $TcUrl | Out-Host
      if ($LASTEXITCODE -ne 0) { throw "the download failed (curl exit code $LASTEXITCODE)" }
    } else {
      $ProgressPreference = 'SilentlyContinue'
      Invoke-WebRequest -Uri $TcUrl -OutFile $zip -UseBasicParsing
    }
    $hash = (Get-FileHash $zip -Algorithm SHA256).Hash
    if ($hash -ne $TcSha256) { throw "the downloaded archive has SHA-256 $hash, expected $TcSha256" }
  }
  Write-Host "unpacking the toolchain into $root (about 2 GB, a few minutes)"
  if (Test-Path $root) { Remove-Item -Recurse -Force $root }
  New-Item -ItemType Directory -Force $root | Out-Null
  $tar = Get-Command tar.exe -ErrorAction SilentlyContinue
  if ($tar) {
    & $tar.Source -xf $zip -C $root | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "unpacking failed (tar exit code $LASTEXITCODE)" }
  } else {
    $ProgressPreference = 'SilentlyContinue'
    Expand-Archive -Path $zip -DestinationPath $root
  }
  Set-Content -Path $stamp -Value $TcName -Encoding ASCII
  if (-not $KeepArchive) { Remove-Item $zip }
  return (Join-Path $root 'mingw32')
}

$python = Find-Python
if (-not $Toolchain) { $Toolchain = Get-Toolchain }
$bin = Join-Path $Toolchain 'bin'
foreach ($exe in 'clang.exe', 'i686-w64-mingw32-gcc.exe', 'ld.bfd.exe', 'cmake.exe', 'ninja.exe') {
  if (-not (Test-Path (Join-Path $bin $exe))) { throw "$exe is not in $bin" }
}
# for this process and its children only
$env:PATH = "$bin;$env:PATH"
$env:PYTHONUTF8 = '1'

$buildArgs = @((Join-Path $repo 'port\tools\build_win32.py'))
if ($Only) {
  $buildArgs += @('--only', $Only)
} else {
  if (-not (Get-Command git -ErrorAction SilentlyContinue)) { throw 'git was not found on PATH' }
  & git -C $repo submodule update --init port/extern/aurora port/extern/musyx
  if ($LASTEXITCODE -ne 0) { throw "git submodule update failed (exit code $LASTEXITCODE)" }
  Write-Host ("building " + (& git -C $repo log --oneline -1))
}
if ($Dest) {
  New-Item -ItemType Directory -Force $Dest | Out-Null
  $buildArgs += (Resolve-Path $Dest).Path
}
& $python @buildArgs
if ($LASTEXITCODE -ne 0) { throw "the build failed (exit code $LASTEXITCODE)" }
if (-not $Dest) { $Dest = Join-Path $repo 'build\pc-gfx-win\dist' }
Write-Host "done: $Dest"
