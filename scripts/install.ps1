param(
    [string]$VestaDir = ""
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RootDir   = Split-Path -Parent $ScriptDir
$DistDir   = Join-Path $RootDir "dist"

$DllSrc  = Join-Path $DistDir "MSIMG32.dll"
$DictSrc = Join-Path $DistDir "vesta_zh_cn.json"

if (-not (Test-Path $DllSrc)) {
    throw "未找到 $DllSrc，请先运行 build.sh 编译。"
}
if (-not (Test-Path $DictSrc)) {
    throw "未找到 $DictSrc。"
}

function Resolve-VestaDir([string]$hint) {
    if ($hint) {
        if (Test-Path (Join-Path $hint "VESTA.exe")) { return $hint }
        throw "在目录 $hint 中未找到 VESTA.exe。请通过 -VestaDir 指定正确的 VESTA-win64 目录。"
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
        if ($inputDir -and (Test-Path (Join-Path $inputDir "VESTA.exe"))) { return $inputDir }
    }
    throw "未找到 VESTA.exe。请通过 -VestaDir 指定正确的 VESTA-win64 目录。"
}

$VestaDir = Resolve-VestaDir $VestaDir

$running = Get-Process -Name "VESTA" -ErrorAction SilentlyContinue
if ($running) {
    throw "检测到 VESTA 正在运行，请先关闭所有 VESTA 窗口后再安装。"
}

Copy-Item -Path $DllSrc  -Destination (Join-Path $VestaDir "MSIMG32.dll") -Force
Copy-Item -Path $DictSrc -Destination (Join-Path $VestaDir "vesta_zh_cn.json") -Force

$IniPath = Join-Path $VestaDir "vesta_i18n.ini"
if (-not (Test-Path $IniPath)) {
    "[General]`r`nLanguage=zh`r`nLogUntranslated=0`r`n" | Set-Content -Path $IniPath -Encoding UTF8
}

Write-Host "已成功安装 VESTA 智能中英对照汉化插件到: $VestaDir" -ForegroundColor Green
Write-Host "原版 VESTA.exe 未做任何修改。启动 VESTA 后可点击菜单栏最右侧的 [切换英文] / [一键汉化] 实时切换语言。" -ForegroundColor Cyan
