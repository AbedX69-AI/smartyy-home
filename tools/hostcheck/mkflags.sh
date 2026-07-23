#!/bin/bash
IDF=${IDF_PATH:-$HOME/esp-idf}
T=${1:-esp32}
INCS="-I $(dirname $0)"
if [ "$T" = "esp32c6" ]; then
  ARCH_DIRS="freertos/config/riscv/include freertos/FreeRTOS-Kernel/portable/riscv/include freertos/FreeRTOS-Kernel/portable/riscv/include/freertos riscv/include"
else
  ARCH_DIRS="freertos/config/xtensa/include freertos/FreeRTOS-Kernel/portable/xtensa/include freertos/FreeRTOS-Kernel/portable/xtensa/include/freertos xtensa/include xtensa/$T/include xtensa/deprecated_include"
fi
for d in $ARCH_DIRS; do [ -d "$IDF/components/$d" ] && INCS="$INCS -isystem $IDF/components/$d"; done
for d in \
  esp_common/include esp_hw_support/include esp_hw_support/include/soc \
  esp_hw_support/include/soc/$T esp_hw_support/dma/include esp_hw_support/ldo/include \
  esp_system/include esp_system/port/include esp_system/port/soc \
  esp_rom/include esp_rom/$T soc/include soc/$T soc/$T/include soc/$T/register \
  hal/include hal/$T/include hal/platform_port/include \
  log/include esp_timer/include newlib/platform_include \
  freertos/config/include freertos/config/include/freertos \
  freertos/FreeRTOS-Kernel/include \
  freertos/esp_additions/include \
  esp_driver_gpio/include esp_driver_ledc/include esp_driver_spi/include \
  esp_driver_i2c/include esp_driver_i2s/include esp_driver_rmt/include \
  esp_driver_uart/include esp_driver_gptimer/include esp_driver_pcnt/include \
  esp_driver_touch_sens/include driver/include driver/deprecated \
  driver/i2c/include driver/touch_sensor/include driver/touch_sensor/$T/include \
  esp_event/include esp_netif/include esp_wifi/include esp_wifi/include/local \
  esp_coex/include nvs_flash/include esp_partition/include app_update/include \
  esp_app_format/include bootloader_support/include esp_mm/include \
  heap/include esp_pm/include esp_vfs_console/include vfs/include \
  lwip/include lwip/include/apps lwip/include/apps/sntp lwip/lwip/src/include \
  lwip/port/include lwip/port/esp32xx/include lwip/port/freertos/include \
  esp_phy/include esp_phy/$T/include \
  mqtt/esp-mqtt/include esp_http_server/include esp_http_client/include http_parser tcp_transport/include \
  esp-tls esp-tls/esp-tls-crypto mbedtls/port/include mbedtls/mbedtls/include \
  mbedtls/esp_crt_bundle/include esp_https_ota/include json/cJSON \
  esp_mesh/include wifi_provisioning/include protocomm/include esp_bootloader_format/include bt/host/nimble/nimble/nimble/include bt/host/nimble/nimble/nimble/host/include bt/host/nimble/nimble/porting/nimble/include bt/host/nimble/nimble/porting/npl/freertos/include bt/host/nimble/port/include bt/host/nimble/esp-hci/include \
  console pthread/include esp_ringbuf/include efuse/include efuse/$T/include \
  ; do
  [ -d "$IDF/components/$d" ] && INCS="$INCS -isystem $IDF/components/$d"
done

# extra: zigbee sdk headers (cloned from github)
[ -d "$HOME/esp-zigbee-sdk/components/esp-zigbee-lib/include" ] && INCS="$INCS -isystem $HOME/esp-zigbee-sdk/components/esp-zigbee-lib/include"
[ -d "$HOME/esp-zboss/include" ] && INCS="$INCS -isystem $HOME/esp-zboss/include -isystem $HOME/esp-zboss/include/zcl"

[ -d "$HOME/esp-protocols/components/mdns/include" ] && INCS="$INCS -isystem $HOME/esp-protocols/components/mdns/include"
echo "$INCS"
