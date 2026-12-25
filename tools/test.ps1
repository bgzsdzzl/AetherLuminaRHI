# AetherLuminaRHI - 测试运行工具
# 使用方法: .\test.ps1 [All|Core|Render|Detailed]

param(
    [ValidateSet("All", "Core", "Render", "Detailed")]
    [string]$TestType = "All"
)

$ErrorActionPreference = "Stop"

function Run-CoreTests {
    Write-Host "========================================" -ForegroundColor Cyan
    Write-Host "Running Core Tests" -ForegroundColor Cyan
    Write-Host "========================================" -ForegroundColor Cyan

    $script = @"
    cd /d F:\rhi
    if (Test-Path build-msvc) { ctest --test-dir build-msvc -R core -V }
    if (Test-Path build) { ctest --test-dir build -R core -V }
    if (Test-Path build-wsl) { ctest --test-dir build-wsl -R core -V }
"@

    Set-Content -Path test_core_temp.bat -Value $script -Encoding ASCII
    try {
        cmd /c test_core_temp.bat
    } finally {
        Remove-Item test_core_temp.bat -Force
    }
}

function Run-RenderTests {
    Write-Host "========================================" -ForegroundColor Green
    Write-Host "Running Render Tests" -ForegroundColor Green
    Write-Host "========================================" -ForegroundColor Green

    $script = @"
    cd /d F:\rhi
    if (Test-Path build-msvc) { ctest --test-dir build-msvc -R render -V }
    if (Test-Path build) { ctest --test-dir build -R render -V }
    if (Test-Path build-wsl) { ctest --test-dir build-wsl -R render -V }
"@

    Set-Content -Path test_render_temp.bat -Value $script -Encoding ASCII
    try {
        cmd /c test_render_temp.bat
    } finally {
        Remove-Item test_render_temp.bat -Force
    }
}

function Run-Detailed {
    Write-Host "========================================" -ForegroundColor Yellow
    Write-Host "Running Detailed Tests (All)" -ForegroundColor Yellow
    Write-Host "========================================" -ForegroundColor Yellow

    $script = @"
    cd /d F:\rhi
    if (Test-Path build-msvc) { ctest --test-dir build-msvc -V }
    if (Test-Path build) { ctest --test-dir build -V }
    if (Test-Path build-wsl) { ctest --test-dir build-wsl -V }
"@

    Set-Content -Path test_detailed_temp.bat -Value $script -Encoding ASCII
    try {
        cmd /c test_detailed_temp.bat
    } finally {
        Remove-Item test_detailed_temp.bat -Force
    }
}

# 主流程
Write-Host "🫧 AetherLuminaRHI 测试工具" -ForegroundColor Magenta
Write-Host ""

switch ($TestType) {
    "Core" { Run-CoreTests }
    "Render" { Run-RenderTests }
    "Detailed" { Run-Detailed }
    "All" {
        Run-CoreTests
        Write-Host ""
        Run-RenderTests
    }
}

Write-Host "✅ 测试完成！" -ForegroundColor Green

