param([string]$BuildDir = 'verify-build',[string]$Cmake = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe')
$ErrorActionPreference = 'Stop'
$srcHash='9fcbb7171f6ac383f5b391175d6fb3acde5e64c4c4727274eade84ed0998fcc1'
$nasmHash='3ee4782247bcb874378d02f7eab4e294a84d3d15f3f6ee2de2f47a46aa7226e6'
function Fetch([string]$url,[string]$file,[string]$sha) {
    if (!(Test-Path -LiteralPath $file)) {Invoke-WebRequest -Uri $url -OutFile $file}
    if ((Get-FileHash -LiteralPath $file).Hash -ne $sha) {throw "SHA-256 mismatch: $file"}
}
Fetch 'https://codeload.github.com/mozilla/mozjpeg/tar.gz/refs/tags/v4.1.5' 'mozjpeg-4.1.5.tar.gz' $srcHash
Fetch 'https://www.nasm.us/pub/nasm/releasebuilds/2.16.03/win64/nasm-2.16.03-win64.zip' 'nasm.zip' $nasmHash
tar -xf mozjpeg-4.1.5.tar.gz
if ($LASTEXITCODE -ne 0) {throw 'Cannot unpack MozJPEG'}
tar -xf nasm.zip nasm-2.16.03/nasm.exe
if ($LASTEXITCODE -ne 0) {throw 'Cannot unpack NASM'}
$nasmExe = (Resolve-Path -LiteralPath 'nasm-2.16.03/nasm.exe').Path
$cfg=@('-G','Visual Studio 17 2022','-A','x64','-T','v143,version=14.44.35207','-DCMAKE_POLICY_VERSION_MINIMUM=3.5','-DCMAKE_SYSTEM_NAME=Windows','-DCMAKE_SYSTEM_PROCESSOR=AMD64','-DCMAKE_SYSTEM_VERSION=10.0.26100.0','-DBUILD=4.1.5','-DPNG_SUPPORTED=OFF','-DENABLE_SHARED=OFF','-DENABLE_STATIC=ON','-DWITH_TURBOJPEG=OFF','-DREQUIRE_SIMD=ON',"-DCMAKE_ASM_NASM_COMPILER=$nasmExe",'-DCMAKE_EXE_LINKER_FLAGS=/Brepro','-DCMAKE_C_FLAGS=/Brepro /D_CRT_SECURE_NO_WARNINGS','-DWITH_CRT_DLL=OFF')
& $Cmake -S mozjpeg-4.1.5 -B $BuildDir @cfg
if ($LASTEXITCODE -ne 0) {throw 'Cannot configure MozJPEG'}
& $Cmake --build $BuildDir --config Release --target cjpeg-static --parallel 4
if ($LASTEXITCODE -ne 0) {throw 'Cannot build MozJPEG'}
$binary = Get-FileHash -LiteralPath "$BuildDir/Release/cjpeg-static.exe"
if ($binary.Hash -ne 'BD22C930FE596FA9D78EAA85A3E6D77C42BEDD5A6D540D687EC52F87479F992A') {
    throw "构建产物与当前锁定的 Windows x64 二进制不一致：$($binary.Hash)"
}
$binary
