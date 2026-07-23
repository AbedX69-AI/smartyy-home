#!/bin/bash
# Host syntax check of all firmware sources against real ESP-IDF v5.3 headers.
SRC="${PROJECT_ROOT:-$(cd $(dirname $0)/../.. && pwd)}"
FLAGS=$(bash $(dirname $0)/mkflags.sh)
# Project include dirs: every component dir with a header
PROJ_INC=""
while IFS= read -r d; do PROJ_INC="$PROJ_INC -I \"$d\""; done < <(find "$SRC/components" -name "*.h" -exec dirname {} \; | sort -u)
OUT=$(dirname $0)/results.txt
LVGL_INC="-I ${LVGL_PATH:-$HOME/lvgl} -I ${LVGL_PATH:-$HOME/lvgl}/src -DLV_CONF_SKIP=1 -DLV_FONT_MONTSERRAT_16=1 -DLV_FONT_MONTSERRAT_28=1"
: > $OUT
FAIL=0; PASS=0
while IFS= read -r f; do
  rel=${f#"$SRC/"}
  extra=""
  TGT=esp32
  case "$f" in
    */devices/controller/*|*/devices/room-controller/*) TGT=esp32s3;;
    */devices/smart-light/*) TGT=esp32;;  # c6 riscv intrinsics not host-checkable; code is target-agnostic
  esac
  FLAGS=$(bash $(dirname $0)/mkflags.sh $TGT)
  ARCHDEF="-D__XTENSA__"; [ "$TGT" = "esp32c6" ] && ARCHDEF=""
  case "$f" in */devices/*) dmain=$(dirname "$f"); extra="-I \"$dmain\"";; esac
  errs=$(eval g++ -fsyntax-only -fpermissive -std=gnu++2a -include $(dirname $0)/prelude.h -DESP_PLATFORM $ARCHDEF -I $(dirname $0)/shim $FLAGS $LVGL_INC $PROJ_INC $extra '"$f"' 2>&1 | grep -E "error:" | head -6)
  if [ -n "$errs" ]; then
    FAIL=$((FAIL+1)); echo "FAIL $rel" >> $OUT; echo "$errs" | sed 's/^/    /' >> $OUT
  else
    PASS=$((PASS+1)); echo "PASS $rel" >> $OUT
  fi
done < <(find "$SRC/components" "$SRC/devices" -name "*.cpp" | sort)
echo "PASS=$PASS FAIL=$FAIL" >> $OUT
echo "PASS=$PASS FAIL=$FAIL"
