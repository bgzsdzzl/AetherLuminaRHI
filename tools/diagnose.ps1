# AetherLuminaRHI - 诊断工具
# 使用方法: .\diagnose.ps1

$ErrorActionPreference = "Stop"

Write-Host "🫧 AetherLuminaRHI 诊断工具" -ForegroundColor Magenta
Write-Host ""

# 1. 检查 Vulkan
Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Checking Vulkan" -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan

$vulkanCheck = @"
    vulkaninfo --summary 2>$null
"@

Set-Content -Path check_vulkan_temp.bat -Value $vulkanCheck -Encoding ASCII
try {
    cmd /c check_vulkan_temp.bat
} finally {
    Remove-Item check_vulkan_temp.bat -Force
}

# 2. 检查 D3D12
Write-Host ""
Write-Host "========================================" -ForegroundColor Green
Write-Host "Checking D3D12" -ForegroundColor Green
Write-Host "========================================" -ForegroundColor Green

$d3d12Check = @"
    powershell -Command "Get-WmiObject -Namespace 'root\wmi' -Class 'MSFT_D3D12DeviceInfo' 2>$null | Select-Object Name, FeatureLevel"
    powershell -Command "Get-WmiObject -Namespace 'root\wmi' -Class 'MSFT_D3D12Enabled' 2>$null | Select-Object Enabled"
"@

Set-Content -Path check_d3d12_temp.bat -Value $d3d12Check -Encoding ASCII
try {
    cmd /c check_d3d12_temp.bat
} finally {
    Remove-Item check_d3d12_temp.bat -Force
}

# 3. 检查编译器
Write-Host ""
Write-Host "========================================" -ForegroundColor Yellow
Write-Host "Checking Compilers" -ForegroundColor Yellow
Write-Host "========================================" -ForegroundColor Yellow

$compilerCheck = @"
    cl 2>&1
    g++ --version
    clang++ --version
"@

Set-Content -Path check_compiler_temp.bat -Value $compilerCheck -Encoding ASCII
try {
    cmd /c check_compiler_temp.bat
} finally {
    Remove-Item check_compiler_temp.bat -Force
}

# 4. 检查 CMake
Write-Host ""
Write-Host "========================================" -ForegroundColor Yellow
Write-Host "Checking CMake" -ForegroundColor Yellow
Write-Host "========================================" -ForegroundColor Yellow

$cmakeCheck = @"
    cmake --version
"@

Set-Content -Path check_cmake_temp.bat -Value $cmakeCheck -Encoding ASCII
try {
    cmd /c check_cmake_temp.bat
} finally {
    Remove-Item check_cmake_temp.bat -Force
}

# 5. 检查 Vulkan SDK
Write-Host ""
Write-Host "========================================" -ForegroundColor Yellow
Write-Host "Checking Vulkan SDK" -ForegroundColor Yellow
Write-Host "========================================" -ForegroundColor Yellow

$vulkanSdkCheck = @"
    echo `$env:VULKAN_SDK
"@

Set-Content -Path check_vulkan_sdk_temp.bat -Value $vulkanSdkCheck -Encoding ASCII
try {
    cmd /c check_vulkan_sdk_temp.bat
} finally {
    Remove-Item check_vulkan_sdk_temp.bat -Force
}

Write-Host ""
Write-Host "✅ 诊断完成！" -ForegroundColor Green

