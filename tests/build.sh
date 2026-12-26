#!/bin/sh
# Builds the firmware from this checkout instead of from GitHub.
# Usage: tests/build.sh [m5stickc-plus|commander-link] [config|compile]
set -e
repo=$(cd "$(dirname "$0")/.." && pwd)
package=${1:-m5stickc-plus}
out=${BUILD_DIR:-/tmp/commander-link-build}/$package
mkdir -p "$out"
cp "$repo"/*.yaml "$out/"
sed -i "s#source: github://.*#source: {type: local, path: $repo/components}#; /refresh: always/d" "$out/commander-link.yaml"
cat > "$out/device.yaml" <<YAML
esphome:
  name: commander-link
esp32:
  board: m5stick-c
  framework:
    type: esp-idf
logger:
api:
# Off only in this test build: it downloads an extra component.
mdns:
  disabled: true
ota:
  - platform: esphome
wifi:
  ssid: test
  password: testtest
packages:
  link: !include $package.yaml
YAML
cd "$out"
esphome "${2:-compile}" device.yaml
