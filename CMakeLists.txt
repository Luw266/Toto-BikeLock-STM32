cmake_minimum_required(VERSION 3.20)
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER arm-none-eabi-gcc CACHE FILEPATH "Arm GCC")
set(CMAKE_ASM_COMPILER "${CMAKE_C_COMPILER}" CACHE FILEPATH "Arm assembler")
project(BikeLock_F407 C ASM)

set(base "${CMAKE_CURRENT_SOURCE_DIR}/Board")
set(lcd "${CMAKE_CURRENT_SOURCE_DIR}/TFT_LCD_HX8357DN")
set(touch "${CMAKE_CURRENT_SOURCE_DIR}/TOUCH_HX8357DN")
set(ui "${CMAKE_CURRENT_SOURCE_DIR}/RideUI")
set(hal "${base}/Drivers/STM32F4xx_HAL_Driver")
set(lvgl "${base}/Drivers/lvgl")
set(kernel "${CMAKE_CURRENT_SOURCE_DIR}/FreeRTOS"
    CACHE PATH "FreeRTOS Kernel source directory")
set(port "${kernel}/portable/GCC/ARM_CM4F")
file(GLOB_RECURSE lv_sources CONFIGURE_DEPENDS "${lvgl}/src/*.c")
file(GLOB hal_sources CONFIGURE_DEPENDS "${hal}/Src/*.c")
list(FILTER hal_sources EXCLUDE REGEX "_template\\.c$")

add_executable(BikeLock_F407.elf main.c board_time.c wifi_probe.c wifi_rx.c performance.c motion.c storage.c
    App/runtime.c App/lock.c App/display.c App/supervisor.c
    Bsp/panel.c Services/power.c Services/diagnostics.c
    Services/net_config.c Services/portal.c Services/provision.c
    "${base}/Core/Src/usart.c" "${base}/Core/Src/system_stm32f4xx.c"
    "${base}/Core/Src/syscalls.c" "${base}/Core/Src/sysmem.c"
    "${base}/Core/Startup/startup_stm32f407zgtx.s"
    "${lcd}/tftlcd.c" "${touch}/touch.c" "${touch}/24cxx.c" "${touch}/iic.c"
    "${lvgl}/examples/porting/lv_port_disp_template.c"
    "${lvgl}/examples/porting/lv_port_indev_template.c"
    "${ui}/ride_screen.c" "${ui}/ride_font.c"
    "${kernel}/tasks.c" "${kernel}/list.c" "${kernel}/queue.c"
    "${kernel}/portable/MemMang/heap_4.c" "${port}/port.c"
    ${hal_sources} ${lv_sources})
target_include_directories(BikeLock_F407.elf PRIVATE
    . "${base}/Core/Inc" "${lcd}" "${touch}" "${ui}" "${hal}/Inc"
    "${base}/Drivers/CMSIS/Include" "${base}/Drivers/CMSIS/Device/ST/STM32F4xx/Include"
    "${lvgl}" "${lvgl}/examples/porting" "${kernel}/include" "${port}")
target_compile_definitions(BikeLock_F407.elf PRIVATE STM32F407xx USE_HAL_DRIVER LV_CONF_INCLUDE_SIMPLE)
target_compile_features(BikeLock_F407.elf PRIVATE c_std_11)
set(arch -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard)
set(linker_script "${base}/STM32F407ZGTX_FLASH.ld")
option(BIKE_OTA "构建带独立引导程序的 OTA 固件" OFF)
if(BIKE_OTA)
    include(ota/targets.cmake)
endif()
set_property(TARGET BikeLock_F407.elf APPEND PROPERTY LINK_DEPENDS "${linker_script}")
target_compile_options(BikeLock_F407.elf PRIVATE ${arch} -Os -g2 -ffunction-sections -fdata-sections)
target_link_options(BikeLock_F407.elf PRIVATE ${arch} "-T${linker_script}"
    --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections,-Map=BikeLock_F407.map)
target_link_libraries(BikeLock_F407.elf PRIVATE m)
add_custom_command(TARGET BikeLock_F407.elf POST_BUILD
    COMMAND "${CMAKE_OBJCOPY}" -O ihex $<TARGET_FILE:BikeLock_F407.elf> BikeLock_F407.hex
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/BikeLock_F407.hex" VERBATIM)
