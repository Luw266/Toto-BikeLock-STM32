# Toto · STM32F407 共享单车智能终端

基于 STM32F407ZGT6 和 FreeRTOS 的局域网共享单车终端原型。ESP8266 负责联网，Node.js 后台处理设备消息、模拟订单和广告配置。锁态在屏幕上模拟显示，未接实体舵机、蜂鸣器或真实支付。

## 系统架构

![系统架构](docs/图解/系统架构.svg)

## 主要功能

- FreeRTOS 划分锁控、显示、通信和存储任务，使用队列与任务通知传递消息。
- UART 循环 DMA 接收 ESP-AT 数据，MQTT 传输命令和状态，HMAC 实现消息认证。
- LVGL 显示锁态、动态二维码和远程广告。MPU6050 检测移动，支持离线告警补传。
- Bootloader 配合外部 SPI Flash 实现 OTA 分片下载、续传、校验、试运行确认及回滚。
- 独立看门狗监测任务心跳，保存故障现场与业务快照。UDP 辅助发现局域网后台。
- Web 后台提供模拟骑行、订单记录、设备控制和运行诊断。

## 目录

| 目录 | 内容 |
| --- | --- |
| App、Services | 业务任务、网络配置、诊断与电源管理 |
| Board、Bsp | 芯片库和板级支持 |
| FreeRTOS、RideUI | 内核和骑行界面 |
| ota | 引导程序、镜像打包、校验与升级接收 |
| host | Node.js 后台、网页和自动化测试 |
| TFT_LCD_HX8357DN、TOUCH_HX8357DN | 屏幕与触摸驱动 |

## 本机运行

安装 Node.js 24。Windows 下双击 `启动后台.bat`，或在根目录运行 `node host/bike_mqtt_server.js`。打开 [本机后台](http://127.0.0.1:8088/admin)。

首次运行需要先完成下方 OTA 构建以生成本机配对密钥。后台管理口令首次启动时在本地生成。电脑和设备需要处在允许互访的局域网，ESP8266 使用 2.4 GHz Wi-Fi。换网时长按 KEY1 约 7 秒，按屏幕提示连接临时热点并配置。

## 构建与烧录

使用 STM32CubeIDE 导入根目录已有的 `.project`。OTA 构建需要 Windows、STM32CubeIDE 的 Arm GCC、CMake、Ninja 和 Node.js。

```powershell
.\构建OTA.ps1 -Version 1 -IDE "D:\\STM32CubeIDE\\STM32CubeIDE"
```

将 IDE 路径替换为实际安装目录。产物位于 `Firmware/OTA/v1`。首次安装需使用对应的 `factory.bin` 和 STM32CubeProgrammer。已安装兼容引导程序的设备通过后台下发更高版本的 `.ota` 文件。普通 IDE 下载可能覆盖引导程序。

构建时会在本地生成随机 `ota/.pair-key`。设备与后台必须使用同一份配对材料。密钥、生成的固件和构建目录均不得公开。此仓库不提供原设备的密钥或预编译固件。

## 离线测试

```powershell
node --test host/*.test.js
node host/test-network.js gcc
node host/test-power.js gcc
```

C 端模拟测试需要本机 GCC。可通过 `BIKE_CHANNEL_CC` 指定 GCC 完整路径以启用 C 端认证测试。OTA 主机测试使用临时随机密钥和合成镜像。

## 可靠性验证

原型曾在实板验证未确认试运行后的看门狗复位与 OTA 回滚、断电后的存档恢复、旧服务器地址失效后的自动发现。原始设备日志和密钥未包含在仓库中。

![任务关系](docs/图解/任务关系.svg)

![OTA 回滚](docs/图解/OTA回滚.svg)

## 范围与许可

此项目用于教学与局域网演示。通信消息采用认证机制，链路未提供 TLS 加密。量产前需评估密钥生命周期、物理锁反馈、长期运行和安全性。第三方组件的许可见各目录中的许可证文件。
