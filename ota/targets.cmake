set(BIKE_VERSION 1 CACHE STRING "应用版本号")
if(NOT BIKE_VERSION MATCHES "^[1-9][0-9]*$" OR BIKE_VERSION GREATER 2147483647)
    message(FATAL_ERROR "请输入 1 至 2147483647 的整数版本号")
endif()
find_program(NODE_EXE node REQUIRED)
set(out "${CMAKE_CURRENT_BINARY_DIR}")
file(READ "${linker_script}" original)
string(REPLACE "ORIGIN = 0x8000000,   LENGTH = 1024K" "ORIGIN = 0x8010000,   LENGTH = 960K" app_ld "${original}")
if(app_ld STREQUAL original)
    message(FATAL_ERROR "原始链接脚本布局已变化")
endif()
string(REPLACE "KEEP(*(.isr_vector))" "KEEP(*(.isr_vector))\n    . = 0x200; KEEP(*(.app_info))" app_ld "${app_ld}")
string(REPLACE "LENGTH = 1024K" "LENGTH = 63K" boot_ld "${original}")
file(WRITE "${out}/app.ld" "${app_ld}")
file(WRITE "${out}/boot.ld" "${boot_ld}\nSECTIONS { .pair_key 0x0800fc00 : { KEEP(*(.pair_key)) } }\n")
set(linker_script "${out}/app.ld")
execute_process(COMMAND "${NODE_EXE}" "${CMAKE_CURRENT_SOURCE_DIR}/ota/build.js" "${out}" key COMMAND_ERROR_IS_FATAL ANY)
set(common ota/integrity.c ota/journal.c)
target_sources(BikeLock_F407.elf PRIVATE ota/receiver.c ota/channel.c ${common})
target_compile_definitions(BikeLock_F407.elf PRIVATE BIKE_OTA BIKE_VERSION=${BIKE_VERSION})
add_executable(boot.elf ota/boot.c storage.c ${common} "${base}/Core/Startup/startup_stm32f407zgtx.s"
    "${base}/Core/Src/syscalls.c"
    "${base}/Core/Src/system_stm32f4xx.c" "${hal}/Src/stm32f4xx_hal_gpio.c")
target_include_directories(boot.elf PRIVATE "${out}" $<TARGET_PROPERTY:BikeLock_F407.elf,INCLUDE_DIRECTORIES>)
target_compile_definitions(boot.elf PRIVATE STM32F407xx USE_HAL_DRIVER BOOTLOADER BIKE_OTA)
target_compile_options(boot.elf PRIVATE ${arch} -Os -ffunction-sections -fdata-sections)
target_link_options(boot.elf PRIVATE ${arch} "-T${out}/boot.ld" --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections,-Map=boot.map)
set_property(TARGET boot.elf APPEND PROPERTY LINK_DEPENDS "${out}/boot.ld")
add_custom_target(package ALL
    COMMAND "${CMAKE_OBJCOPY}" -O binary --gap-fill 0xff $<TARGET_FILE:BikeLock_F407.elf> app.bin
    COMMAND "${CMAKE_OBJCOPY}" -O binary --gap-fill 0xff $<TARGET_FILE:boot.elf> boot.bin
    COMMAND "${NODE_EXE}" "${CMAKE_CURRENT_SOURCE_DIR}/ota/build.js" "${out}" "${BIKE_VERSION}"
    DEPENDS BikeLock_F407.elf boot.elf VERBATIM)
