[CmdletBinding()]
param(
  [string]$Dependencies = "$env:LOCALAPPDATA\WinShunImageCompress-build",
  [string]$QtRoot,
  [string]$BuildDir,
  [string]$HostQt,
  [switch]$SkipTests
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$Dependencies = [IO.Path]::GetFullPath($Dependencies)
if (!$BuildDir) { $BuildDir = Join-Path $root 'build/native' }
$BuildDir = [IO.Path]::GetFullPath($BuildDir)
$lock = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'native-deps.lock.json') | ConvertFrom-Json
function Run([string]$Program, [string[]]$ArgumentList) {
  & $Program @ArgumentList
  if ($LASTEXITCODE -ne 0) { throw "$Program exited with code $LASTEXITCODE" }
}
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = (& $vswhere -latest -products '*' -version '[17,18)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath)
if (!$vs) { throw 'Install Visual Studio 2022 with the MSVC x64 desktop workload and Windows SDK.' }
$env:VCPKG_VISUAL_STUDIO_PATH = $vs
$shellModule = Join-Path $vs 'Common7/Tools/Microsoft.VisualStudio.DevShell.dll'
Import-Module $shellModule
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-no_logo -arch=x64 -host_arch=x64'
function PickTool([string]$Name, [string]$Relative) {
  $tool = Get-Command $Name -ErrorAction SilentlyContinue
  if ($tool) { return $tool.Source }
  $found = & $vswhere -products '*' -find $Relative | Select-Object -First 1
  if (!$found) { throw "Missing build tool: $Name" }
  return $found
}
$cmake = PickTool 'cmake.exe' 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja = PickTool 'ninja.exe' 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$python = (Get-Command python.exe).Source
$prepare = @('-B', (Join-Path $PSScriptRoot 'prepare-native.py'), $Dependencies)
if (!$QtRoot) {
  $QtRoot = Join-Path $Dependencies 'qt'
  $prepare += @('--qt', '--cmake', $cmake)
}
Run $python $prepare
$vcpkg = Join-Path $Dependencies 'vcpkg'
if (!(Test-Path "$vcpkg/.git")) {
  Run git @('init', '--object-format=sha1', '--quiet', $vcpkg)
  Run git @('-C', $vcpkg, 'fetch', '--depth=1', 'https://github.com/microsoft/vcpkg.git', $lock.vcpkg.commit)
  Run git @('-C', $vcpkg, 'checkout', '--detach', 'FETCH_HEAD')
}
if ((& git -C $vcpkg rev-parse HEAD) -ne $lock.vcpkg.commit) { throw 'Unexpected vcpkg revision. Use a fresh build cache.' }
if (!(Test-Path "$vcpkg/vcpkg.exe")) { Run "$vcpkg/bootstrap-vcpkg.bat" @('-disableMetrics') }
$env:VCPKG_DISABLE_METRICS = '1'
if (!$env:VCPKG_MAX_CONCURRENCY) { $env:VCPKG_MAX_CONCURRENCY = [Math]::Min(12,[Environment]::ProcessorCount) }
# libavif.pc in this revision requires libjpeg.pc during port validation.
Run "$vcpkg/vcpkg.exe" @("install","--classic","--vcpkg-root",$vcpkg,"--triplet",$lock.vcpkg.triplet,"libjpeg-turbo")
Run "$vcpkg/vcpkg.exe" (@('install','--classic','--vcpkg-root', $vcpkg,'--triplet',$lock.vcpkg.triplet) + $lock.vcpkg.ports)
$test = if ($SkipTests) { 'OFF' } else { 'ON' }
Run $cmake @('-S',$root,'-B',$BuildDir,'-G','Ninja',"-DCMAKE_MAKE_PROGRAM=$ninja",'-DCMAKE_BUILD_TYPE=Release',
    "-DCMAKE_TOOLCHAIN_FILE=$vcpkg/scripts/buildsystems/vcpkg.cmake","-DVCPKG_TARGET_TRIPLET=$($lock.vcpkg.triplet)",
    '-DVCPKG_APPLOCAL_DEPS=OFF',"-DCMAKE_PREFIX_PATH=$QtRoot","-DNATIVE_DEPS=$Dependencies/native-deps","-DBUILD_TESTING=$test")
Run $cmake @('--build',$BuildDir,'--parallel',[string]$env:VCPKG_MAX_CONCURRENCY)
Run $cmake @('--install',$BuildDir,'--prefix',"$BuildDir/stage")
if (!$SkipTests) {
  $qtBin = if ($HostQt) { $HostQt } else { Join-Path $QtRoot 'bin' }
  $env:PATH = "$qtBin;$Dependencies/native-deps/heif/bin;$env:PATH"
  $env:QT_PLUGIN_PATH = if ($HostQt) { $HostQt } else { Join-Path $QtRoot 'plugins' }
  $env:QT_QPA_PLATFORM_PLUGIN_PATH = Join-Path $env:QT_PLUGIN_PATH 'platforms'
  $env:QML_IMPORT_PATH = if ($HostQt) { Join-Path $HostQt 'qml' } else { Join-Path $QtRoot 'qml' }
  $env:QML2_IMPORT_PATH = $env:QML_IMPORT_PATH
  Run (Join-Path (Split-Path $cmake) 'ctest.exe') @('--test-dir',$BuildDir,'--output-on-failure')
}
Write-Output (Join-Path $BuildDir 'stage/WinShunImageCompress.exe')
