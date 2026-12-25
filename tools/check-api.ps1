# AetherLuminaRHI - API 检查工具
# 使用方法: .\check-api.ps1

$ErrorActionPreference = "Stop"

Write-Host "🫧 AetherLuminaRHI API 检查工具" -ForegroundColor Magenta
Write-Host ""

# 1. 检查 RHI 版本
Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Checking RHI Version" -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan

$versionCheck = @"
    cd /d F:\rhi
    cmake -P CMakeLists.txt 2>$null | Select-String "PROJECT_VERSION"
"@

Set-Content -Path check_version_temp.bat -Value $versionCheck -Encoding ASCII
try {
    cmd /c check_version_temp.bat
} finally {
    Remove-Item check_version_temp.bat -Force
}

# 2. 检查后端支持
Write-Host ""
Write-Host "========================================" -ForegroundColor Green
Write-Host "Checking Backend Support" -ForegroundColor Green
Write-Host "========================================" -ForegroundColor Green

$backendCheck = @"
    cd /d F:\rhi
    echo "Checking Vulkan..."
    if (Test-Path build-wsl) {
        cd build-wsl
        ./check_backends 2>$null
    } else {
        echo "⚠️  build-wsl not found, skipping backend check"
    }
"@

Set-Content -Path check_backend_temp.bat -Value $backendCheck -Encoding ASCII
try {
    cmd /c check_backend_temp.bat
} finally {
    Remove-Item check_backend_temp.bat -Force
}

# 3. 检查编译器版本
Write-Host ""
Write-Host "========================================" -ForegroundColor Yellow
Write-Host "Checking Compiler Versions" -ForegroundColor Yellow
Write-Host "========================================" -ForegroundColor Yellow

$compilerVersions = @"
    echo "MSVC:"
    cl 2>&1 | Select-String "Version"

    echo "`nGCC:"
    g++ --version | Select-String "gcc"

    echo "`nClang:"
    clang++ --version | Select-String "clang"
"@

Set-Content -Path check_compiler_versions_temp.bat -Value $compilerVersions -Encoding ASCII
try {
    cmd /c check_compiler_versions_temp.bat
} finally {
    Remove-Item check_compiler_versions_temp.bat -Force
}

# 4. 检查 CMake 配置
Write-Host ""
Write-Host "========================================" -ForegroundColor Yellow
Write-Host "Checking CMake Configuration" -ForegroundColor Yellow
Write-Host "========================================" -ForegroundColor Yellow

$cmakeConfig = @"
    cd /d F:\rhi
    if (Test-Path build-msvc) {
        echo "MSVC build found"
    }
    if (Test-Path build) {
        echo "MinGW build found"
    }
    if (Test-Path build-wsl) {
        echo "WSL build found"
    }
"@

Set-Content -Path check_cmake_config_temp.bat -Value $cmakeConfig -Encoding ASCII
try {
    cmd /c check_cmake_config_temp.bat
} finally {
    Remove-Item check_cmake_config_temp.bat -Force
}

# 5. 检查测试状态
Write-Host ""
Write-Host "========================================" -ForegroundColor Yellow
Write-Host "Checking Test Status" -ForegroundColor Yellow
Write-Host "========================================" -ForegroundColor Yellow

$testStatus = @"
    cd /d F:\rhi
    if (Test-Path build-msvc) {
        echo "MSVC tests:"
        ctest --test-dir build-msvc --show-only 2>$null | Select-String "Test #"
    }
    if (Test-Path build) {
        echo "`nMinGW tests:"
        ctest --test-dir build --show-only 2>$null | Select-String "Test #"
    }
    if (Test-Path build-wsl) {
        echo "`nWSL tests:"
        ctest --test-dir build-wsl --show-only 2>$null | Select-String "Test #"
    }
"@

Set-Content -Path check_test_status_temp.bat -Value $testStatus -Encoding ASCII
try {
    cmd /c check_test_status_temp.bat
} finally {
    Remove-Item check_test_status_temp.bat -Force
}

Write-Host ""
Write-Host "✅ 检查完成！" -ForegroundColor Green

