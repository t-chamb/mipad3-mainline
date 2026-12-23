#!/bin/bash
# gles-caselist.sh [MUSTPASS_DIR]: the GLES case lists for tablet-driver.sh gles-push, taken
# from the aosp_mustpass lists that build-deqp-gles.sh copies (default
# /ssd/tmp/deqp-vk/build-gles/mustpass). Only the groups that sample textures or render into
# them: texture, fbo, pbo and the texture built-ins of the shader tests (texture_functions in
# GLES 2 and 3, builtin_functions.texture_size in GLES 3.1), where the compiler's texture
# lowering and the driver's image views are exercised. Writes gles-cases-MODULE-tex.txt beside
# this script (each through a temporary file, so a reader never sees half a list).
set -euo pipefail
M=${1:-/ssd/tmp/deqp-vk/build-gles/mustpass}
B=$(dirname "$(readlink -f "$0")")
list() {   # MODULE MAIN-LIST REGEX
  grep -E "$3" "$M/$2" > "$B/gles-cases-$1-tex.txt.tmp"
  mv "$B/gles-cases-$1-tex.txt.tmp" "$B/gles-cases-$1-tex.txt"
}
list gles2 gles2-main.txt '^dEQP-GLES2\.functional\.(texture|fbo|shaders\.texture_functions)\.'
list gles3 gles3-main.txt '^dEQP-GLES3\.functional\.(texture|fbo|pbo|shaders\.texture_functions)\.'
list gles31 gles31-main.txt '^dEQP-GLES31\.functional\.(texture|fbo|shaders\.builtin_functions\.texture_size|shaders\.sample_variables)\.'
wc -l "$B"/gles-cases-gles*-tex.txt
