# AetherLuminaRHI - RenderGraph 可视化工具
# 使用方法: .\graphviz.ps1 [OutputFile] [Open]

param(
    [string]$OutputFile = "rendergraph.dot",
    [switch]$Open
)

$ErrorActionPreference = "Stop"

Write-Host "🫧 AetherLuminaRHI RenderGraph 可视化工具" -ForegroundColor Magenta
Write-Host ""

$script = @"
    cd /d F:\rhi
    if (Test-Path build-wsl) {
        Write-Host "Generating RenderGraph DOT file..."
        cd build-wsl
        ./rendergraph_example 2>&1 | Out-File -FilePath F:\rhi\$OutputFile -Encoding ASCII
        if (`$LASTEXITCODE -eq 0) {
            Write-Host "✅ RenderGraph generated: `$OutputFile" -ForegroundColor Green
            if ('$Open' -eq 'true') {
                Write-Host "Opening Graphviz..."
                dot -Tpng `$OutputFile -o rendergraph.png
                start rendergraph.png
            }
        } else {
            Write-Host "⚠️  RenderGraph example not found or failed" -ForegroundColor Yellow
        }
    } else {
        Write-Host "❌ build-wsl directory not found!" -ForegroundColor Red
    }
"@

Set-Content -Path graphviz_temp.bat -Value $script -Encoding ASCII
try {
    cmd /c graphviz_temp.bat
} finally {
    Remove-Item graphviz_temp.bat -Force
}

Write-Host "✅ 完成！" -ForegroundColor Green

