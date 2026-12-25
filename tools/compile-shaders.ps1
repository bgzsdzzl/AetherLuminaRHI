# AetherLuminaRHI - 着色器编译工具
# 使用方法: .\compile-shaders.ps1 [GLSL|HLSL|All]

param(
    [ValidateSet("GLSL", "HLSL", "All")]
    [string]$ShaderType = "All"
)

$ErrorActionPreference = "Stop"

$shadersDir = "F:\rhi\shaders"

function Compile-Glsl {
    Write-Host "========================================" -ForegroundColor Cyan
    Write-Host "Compiling GLSL to SPIR-V" -ForegroundColor Cyan
    Write-Host "========================================" -ForegroundColor Cyan

    $script = @"
    cd /d F:\rhi
    if (Test-Path shaders) {
        Write-Host "Searching for GLSL files..."
        Get-ChildItem shaders -Filter *.vert.glsl -Recurse | ForEach-Object {
            $out = \$($_.FullName.Replace('.vert.glsl', '.vert.spv').Replace('shaders/', ''))
            Write-Host "Compiling `$_` -> `\$out`"
            glslangValidator -V -o `\$out `\$_.FullName
        }
        Get-ChildItem shaders -Filter *.frag.glsl -Recurse | ForEach-Object {
            $out = \$($_.FullName.Replace('.frag.glsl', '.frag.spv').Replace('shaders/', ''))
            Write-Host "Compiling `$_` -> `\$out`"
            glslangValidator -V -o `\$out `\$_.FullName
        }
        Get-ChildItem shaders -Filter *.comp.glsl -Recurse | ForEach-Object {
            $out = \$($_.FullName.Replace('.comp.glsl', '.comp.spv').Replace('shaders/', ''))
            Write-Host "Compiling `$_` -> `\$out`"
            glslangValidator -V -o `\$out `\$_.FullName
        }
        Write-Host "✅ GLSL compilation complete!"
    } else {
        Write-Host "❌ shaders directory not found!" -ForegroundColor Red
    }
"@

    Set-Content -Path compile_glsl_temp.bat -Value $script -Encoding ASCII
    try {
        cmd /c compile_glsl_temp.bat
    } finally {
        Remove-Item compile_glsl_temp.bat -Force
    }
}

function Compile-Hlsl {
    Write-Host "========================================" -ForegroundColor Green
    Write-Host "Compiling HLSL to DXIL" -ForegroundColor Green
    Write-Host "========================================" -ForegroundColor Green

    $script = @"
    cd /d F:\rhi
    if (Test-Path shaders) {
        Write-Host "Searching for HLSL files..."
        Get-ChildItem shaders -Filter *.vert.hlsl -Recurse | ForEach-Object {
            $out = \$($_.FullName.Replace('.vert.hlsl', '.vert.dxil').Replace('shaders/', ''))
            Write-Host "Compiling `$_` -> `\$out`"
            dxc -T vs_6_0 -E main `\$_.FullName -Fo `\$out
        }
        Get-ChildItem shaders -Filter *.frag.hlsl -Recurse | ForEach-Object {
            $out = \$($_.FullName.Replace('.frag.hlsl', '.frag.dxil').Replace('shaders/', ''))
            Write-Host "Compiling `$_` -> `\$out`"
            dxc -T ps_6_0 -E main `\$_.FullName -Fo `\$out
        }
        Get-ChildItem shaders -Filter *.comp.hlsl -Recurse | ForEach-Object {
            $out = \$($_.FullName.Replace('.comp.hlsl', '.comp.dxil').Replace('shaders/', ''))
            Write-Host "Compiling `$_` -> `\$out`"
            dxc -T cs_6_0 -E main `\$_.FullName -Fo `\$out
        }
        Write-Host "✅ HLSL compilation complete!"
    } else {
        Write-Host "❌ shaders directory not found!" -ForegroundColor Red
    }
"@

    Set-Content -Path compile_hlsl_temp.bat -Value $script -Encoding ASCII
    try {
        cmd /c compile_hlsl_temp.bat
    } finally {
        Remove-Item compile_hlsl_temp.bat -Force
    }
}

# 主流程
Write-Host "🫧 AetherLuminaRHI 着色器编译工具" -ForegroundColor Magenta
Write-Host ""

if ($ShaderType -eq "GLSL" -or $ShaderType -eq "All") {
    Compile-Glsl
    Write-Host ""
}

if ($ShaderType -eq "HLSL" -or $ShaderType -eq "All") {
    Compile-Hlsl
    Write-Host ""
}

Write-Host "✅ 全部完成！" -ForegroundColor Green

