# hostcheck — compile-check firmware without a cross-toolchain

Syntax/semantic-checks every `.cpp` in `components/` + `devices/` against the
**real ESP-IDF headers** using the host `g++`. Catches missing includes, API
drift against IDF, and project-level type errors — everything short of code
generation and linking. It is *not* a substitute for `idf.py build`; use it
where the Xtensa/RISC-V toolchains can't be installed (sandboxes, quick CI
lint stage).

## Usage

```bash
export IDF_PATH=~/esp-idf          # ESP-IDF checkout (headers only, no tools needed)
export LVGL_PATH=~/lvgl            # lvgl v9.x checkout (for controller UI code)
bash tools/hostcheck/check_all.sh  # writes results.txt next to the script
```

Requires IDF submodules for headers only: `mbedtls`, `lwip`, `esp-mqtt`,
`heap/tlsf`, `json/cJSON`, plus (optionally) nimble for the BLE component.

## Files

- `check_all.sh` — iterates all sources, per-device target selection (esp32 / esp32s3)
- `mkflags.sh`   — builds the `-isystem` include list for a given target
- `sdkconfig.h`  — stub Kconfig values (host-check only, mirrors esp32 defaults)
- `prelude.h`    — newlib symbols missing from glibc (`__assert_func`, iovec guard)
- `shim/`        — replacement newlib headers (`sys/reent.h`, `machine/endian.h`, …)

## Known limits (expected FAILs)

- `ble_*` — needs the nimble submodule headers
- `zigbee_manager` — needs the binary `esp-zigbee-lib` managed component headers
- `wifi_http_server` — lwip raw-socket types don't fully resolve against host libc
- ESP32-C6 RISC-V core headers (`rv_utils_*`) aren't host-checkable; C6 devices
  are checked under the esp32 profile (project code is target-agnostic)

None of these are in any device's build closure (`set(COMPONENTS main)`).
