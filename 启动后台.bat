@echo off
setlocal
cd /d "%~dp0"
chcp 65001 >nul
where node.exe >nul 2>nul
if errorlevel 1 (
  echo 请先安装 Node.js 24，并将 node.exe 加入 PATH。
  pause
  exit /b 1
)
node -e "const s=require('net').connect(8088,'127.0.0.1',()=>process.exit(1));s.on('error',()=>process.exit(0))"
if errorlevel 1 (
  echo 本机 8088 端口已在使用。请勿同时运行两份后台。
  echo 如需使用新目录的数据，请先退出原后台。
  pause
  exit /b 1
)
node host\bike_mqtt_server.js
pause
