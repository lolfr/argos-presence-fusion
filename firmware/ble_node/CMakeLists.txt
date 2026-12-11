# mln ble_node — nœud BLE passif (§15 v2 Cœos, 16/09/2026). ESP-IDF v5.3.x, cible esp32 (M5Stack Atom Lite).
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS $ENV{IDF_PATH}/examples/common_components/protocol_examples_common)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(mln_ble_node)
