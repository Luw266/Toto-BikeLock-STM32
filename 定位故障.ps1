param(
    [Parameter(Mandatory=$true)][ValidateRange(1,2147483647)][int]$Version,
    [Parameter(Mandatory=$true)][ValidatePattern('^(0x)?[0-9A-Fa-f]{1,8}$')][string]$PC,
    [ValidatePattern('^(0x)?[0-9A-Fa-f]{1,8}$')][string]$LR,
    [string]$IDE='D:\stmcube\STM32CubeIDE_2.1.0\STM32CubeIDE'
)
$ErrorActionPreference='Stop'
$elf=Join-Path $PSScriptRoot "Firmware\OTA\v$Version\BikeLock_F407.elf"
if (!(Test-Path -LiteralPath $elf)) { throw "没有保存该版本的符号文件，请使用故障发生时的原始 ELF。" }
$tool=Get-ChildItem -LiteralPath "$IDE\plugins" -Filter 'arm-none-eabi-addr2line.exe' -File -Recurse | Select-Object -First 1
if (!$tool) { throw '请用 -IDE 指定 STM32CubeIDE 目录' }
foreach ($value in @($PC,$LR)) {
    if (!$value) { continue }
    $addr=[Convert]::ToUInt32(($value -replace '^0x',''),16) -band 0xfffffffeL
    if ($addr -lt 0x08010000 -or $addr -ge 0x08100000) {
        Write-Output "$value 不在 OTA 应用代码区，跳过。"
        continue
    }
    & $tool.FullName -e $elf -f -C -i -p ('0x{0:X8}' -f $addr)
    if ($LASTEXITCODE) { throw '地址解析失败' }
}
