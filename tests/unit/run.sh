#!/bin/sh
# Builds and runs the tests that need no hardware with the system compiler.
set -eu
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"${CXX:-g++}" -std=c++17 -Wall -Wextra -Werror -Wno-unused-function -I components/awox_mesh -I tests/unit \
  tests/unit/*.cpp components/awox_mesh/mesh_report.cpp components/awox_mesh/mesh_intent.cpp \
  components/awox_mesh/mesh_sender.cpp \
  components/awox_mesh/disco.cpp components/awox_mesh/ledfx.cpp components/awox_mesh/mesh_info.cpp components/awox_mesh/mesh_rules.cpp components/awox_mesh/light_command.cpp components/awox_mesh/group_state.cpp -o "$out/tests"
"$out/tests"
