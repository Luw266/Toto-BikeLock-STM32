param([ValidateRange(1,2147483647)][int]$Version=1,
      [string]$IDE='D:\stmcube\STM32CubeIDE_2.1.0\STM32CubeIDE')
$ErrorActionPreference='Stop'
function Find-BikeTool([string]$Name) {
    $program=Get-ChildItem -LiteralPath "$IDE\plugins" -Filter $Name -File -Recurse | Select-Object -First 1
    if(!$program){throw "找不到 $Name，请指定 STM32CubeIDE 安装目录"}
    return $program.FullName
}
$cm=Find-BikeTool 'cmake.exe'
$nj=Find-BikeTool 'ninja.exe'
$cc=Find-BikeTool 'arm-none-eabi-gcc.exe'
$dir=Join-Path $PSScriptRoot 'build\ota'
& $cm -S $PSScriptRoot -B $dir -G Ninja "-DCMAKE_MAKE_PROGRAM=$nj" "-DCMAKE_C_COMPILER=$cc" "-DBIKE_VERSION=$Version" -DBIKE_OTA=ON
if($LASTEXITCODE){throw '配置失败'}
& $cm --build $dir --parallel 8
if($LASTEXITCODE){throw '编译失败'}
$dest=Join-Path $PSScriptRoot "Firmware\OTA\v$Version"
New-Item -ItemType Directory -Force -Path $dest | Out-Null
Copy-Item -LiteralPath "$dir\factory.bin","$dir\BikeLock-v$Version.ota","$dir\BikeLock_F407.elf" -Destination $dest
Write-Output $dest
