param(
    [string]$VestaDir = ""
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

function Resolve-VestaDir([string]$hint) {
    if ($hint) {
        if (Test-Path $hint) { return $hint }
        throw "未找到目录: $hint"
    }
    $candidates = @(
        "C:\Users\ThinkPad\Apps\VESTA\VESTA-win64",
        (Join-Path $env:USERPROFILE "Apps\VESTA\VESTA-win64"),
        (Join-Path $env:USERPROFILE "Desktop\VESTA-win64"),
        "C:\Program Files\VESTA\VESTA-win64",
        "D:\VESTA\VESTA-win64"
    )
    foreach ($c in $candidates) {
        if ($c -and (Test-Path (Join-Path $c "VESTA.exe"))) { return $c }
    }
    if ([Environment]::UserInteractive) {
        $inputDir = (Read-Host "未自动找到 VESTA-win64，请输入或拖入包含 VESTA.exe 的目录路径").Trim('"').Trim()
        if ($inputDir -and (Test-Path $inputDir)) { return $inputDir }
    }
    throw "未找到 VESTA 目录，请通过 -VestaDir 指定。"
}

$VestaDir = Resolve-VestaDir $VestaDir

$running = Get-Process -Name "VESTA" -ErrorAction SilentlyContinue
if ($running) {
    throw "检测到 VESTA 正在运行，请先关闭所有 VESTA 窗口后再卸载。"
}

$targets = @(
    "MSIMG32.dll",
    "vesta_zh_cn.json",
    "vesta_i18n.ini",
    "vesta_untranslated.log"
)

foreach ($name in $targets) {
    $path = Join-Path $VestaDir $name
    if (Test-Path $path) {
        Remove-Item -Path $path -Force
        Write-Host "已移除: $path" -ForegroundColor Yellow
    }
}

Write-Host "已完全卸载 VESTA 汉化插件，原版 VESTA.exe 未受任何影响。" -ForegroundColor Green
