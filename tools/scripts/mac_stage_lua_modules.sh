#!/bin/sh
## @file mac_stage_lua_modules.sh
## @brief Splits staged Lua module trees into bundle Resources/payload (scripts) and PlugIns/lua (native binaries).

set -eu

if [ "$#" -ne 3 ]; then
  echo "Usage: $0 <build-dir> <resources-payload-dir> <plugins-lua-dir>" >&2
  exit 2
fi

SRC_ROOT=$1
RESOURCES_PAYLOAD_DIR=$2
PLUGINS_LUA_DIR=$3

mkdir -p "$RESOURCES_PAYLOAD_DIR" "$PLUGINS_LUA_DIR"

for subdir in lua socket mime; do
  if [ ! -d "$SRC_ROOT/$subdir" ]; then
    continue
  fi

  mkdir -p "$RESOURCES_PAYLOAD_DIR/$subdir"
  (
    cd "$SRC_ROOT/$subdir"
    find . -type f
  ) | while IFS= read -r rel_path; do
    rel=${rel_path#./}
    case "$rel" in
      *.so | *.dylib)
        dst="$PLUGINS_LUA_DIR/$subdir/$rel"
        ;;
      *)
        dst="$RESOURCES_PAYLOAD_DIR/$subdir/$rel"
        ;;
    esac
    mkdir -p "$(dirname "$dst")"
    cp "$SRC_ROOT/$subdir/$rel" "$dst"
  done
done
