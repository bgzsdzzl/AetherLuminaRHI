# AetherLuminaRHI - 一键构建工具
# 使用方法: .\build.ps1 [MSVC|MinGW|All] [Debug|Release]

param(
    [ValidateSet("MSVC", "MinGW", "All")]
    [string]$Backend = "All",
    [ValidateSet("Debug", "Release")]
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"

function Build-Msvc {
    Write-Host "========================================" -ForegroundColor Cyan
    Write-Host "Building with MSVC ($Config)" -ForegroundColor Cyan
    Write-Host "========================================" -ForegroundColor Cyan

    $script = @"
    call `"$env:VSINSTALLDIR`Common7\Tools\VsDevCmd.bat"
    set VULKAN_SDK=C:\VulkanSDK\1.4.341.1
    cd /d F:\rhi
    cmake -S . -B build-msvc -G 'NMake Makefiles' -DCMAKE_BUILD_TYPE=$Config
    cmake --build build-msvc
    ctest --test-dir build-msvc --output-on-failure --no-compress-output
"@

    Set-Content -Path build_msvc_temp.bat -Value $script -Encoding ASCII
    try {
        cmd /c build_msvc_temp.bat
    } finally {
        Remove-Item build_msvc_temp.bat -Force
    }
}

function Build-Mingw {
    Write-Host "========================================" -ForegroundColor Green
    Write-Host "Building with MinGW ($Config)" -ForegroundColor Green
    Write-Host "========================================" -ForegroundColor Green

    $script = @"
    cd /d F:\rhi
    cmake -S . -B build -G 'MinGW Makefiles' -DCMAKE_BUILD_TYPE=$Config
    cmake --build build -j 4
    ctest --test-dir build --output-on-failure --no-compress-output
"@

    Set-Content -Path build_mingw_temp.bat -Value $script -Encoding ASCII
    try {
        cmd /c build_mingw_temp.bat
    } finally {
        Remove-Item build_mingw_temp.bat -Force
    }
}

function Build-Wsl {
    Write-Host "========================================" -ForegroundColor Yellow
    Write-Host "Building with WSL ($Config)" -ForegroundColor Yellow
    Write-Host "========================================" -ForegroundColor Yellow

    $script = @"
    cd /mnt/f/rhi
    cmake -S . -B build-wsl -DCMAKE_BUILD_TYPE=$Config
    cmake --build build-wsl -j\$(nproc)
    ctest --test-dir build-wsl --output-on-failure --no-compress-output
"@

    Set-Content -Path build_wsl_temp.sh -Value $script -Encoding ASCII
    try {
        wsl bash build_wsl_temp.sh
    } finally {
        Remove-Item build_wsl_temp.sh -Force
    }
}

# 主流程
Write-Host "🫧 AetherLuminaRHI 构建工具" -ForegroundColor Magenta
Write-Host ""

if ($Backend -eq "MSVC" -or $Backend -eq "All") {
    Build-Msvc
    Write-Host ""
}

if ($Backend -eq "MinGW" -or $Backend -eq "All") {
    Build-Mingw
    Write-Host ""
}

if ($Backend -eq "All") {
    Build-Wsl
    Write-Host ""
}

Write-Host "✅ 构建完成！" -ForegroundColor Green

