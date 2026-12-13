#!/usr/bin/env bash
# build-qnx.sh - cross-compile everything for QNX 8.0 x86_64 and stage it.
#
# Tested Dec 12 2026 with QNX SDP 8.0 on the dev host. No llama.cpp patches were needed
# at the pinned commit.
#
# Prerequisites (see SUBMISSION.md "Blocking steps"):
#   - QNX SDP 8.0 installed via QNX Software Center (default ~/qnx800)
#   - cmake >= 3.16, git
#
# usage: qnx/build-qnx.sh [SDP_DIR] [LLAMA_DIR]
#   SDP_DIR    default ~/qnx800
#   LLAMA_DIR  default: clone of upstream llama.cpp at the pinned commit into
#              ./third_party/llama.cpp (not committed; see .gitignore)
set -euo pipefail

HERE=$(cd "$(dirname "$0")/.." && pwd)
SDP=${1:-$HOME/qnx800}
LLAMA=${2:-$HERE/third_party/llama.cpp}
LLAMA_URL=https://github.com/ggml-org/llama.cpp
LLAMA_COMMIT=c5023daf6   # the commit the Linux stand-in was built and measured with
BUILD=$HERE/build-qnx
STAGE=$HERE/qnx/stage

# shellcheck disable=SC1091
source "$SDP/qnxsdp-env.sh"
echo "QNX_HOST=$QNX_HOST"
echo "QNX_TARGET=$QNX_TARGET"
qcc -V 2>&1 | head -5 || true

if [ ! -d "$LLAMA/.git" ]; then
  git clone --filter=blob:none "$LLAMA_URL" "$LLAMA"
  git -C "$LLAMA" checkout "$LLAMA_COMMIT"
fi

# Our QNX porting layer for llama.cpp, if any patches turn out to be needed.
# (Upstream ggml guards Linux-only affinity/NUMA code with __gnu_linux__, so the
# QNX build may need none; record every change here as a .patch.)
shopt -s nullglob
for p in "$HERE"/qnx/patches/*.patch; do
  if git -C "$LLAMA" apply --check "$p" 2>/dev/null; then
    echo "applying $(basename "$p")"
    git -C "$LLAMA" apply "$p"
  else
    echo "skipping $(basename "$p") (already applied or does not apply)"
  fi
done

nice cmake -B "$BUILD" -S "$HERE" \
  -DCMAKE_TOOLCHAIN_FILE="$HERE/cmake/qnx-x86_64.toolchain.cmake" \
  -DCT_LLAMA_DIR="$LLAMA" \
  -DCMAKE_BUILD_TYPE=Release
nice cmake --build "$BUILD" -j"$(nproc)"

rm -rf "$STAGE"
mkdir -p "$STAGE/bin"
cp "$BUILD"/rt_servo "$BUILD"/devllm "$BUILD"/llmcat "$BUILD"/test_core "$STAGE/bin/"
"$QNX_HOST/usr/bin/ntox86_64-strip" "$STAGE"/bin/* || true
file "$STAGE"/bin/* || true
echo "staged QNX binaries in $STAGE/bin"
