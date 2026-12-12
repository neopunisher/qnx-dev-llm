#!/usr/bin/env bash
# make-image.sh - build a QNX 8.0 QEMU disk image containing our binaries and a
# small GGUF model, using the SDP's mkqnximage tool and local/snippets.
#
# Tested Dec 12 2026 with SDP 8.0 on GPU TY (boots under docker/run-qemu.sh).
#
# usage: qnx/make-image.sh MODEL.gguf [SDP_DIR] [IMAGE_DIR]
set -euo pipefail

HERE=$(cd "$(dirname "$0")/.." && pwd)
MODEL=${1:?path to a small GGUF model (qwen2.5-0.5b-instruct-q4_k_m.gguf is ~470 MB)}
SDP=${2:-$HOME/qnx800}
IMG=${3:-$HOME/hackathons/qnx/image}
STAGE=$HERE/qnx/stage

[ -x "$STAGE/bin/devllm" ] || { echo "run qnx/build-qnx.sh first" >&2; exit 1; }
# shellcheck disable=SC1091
source "$SDP/qnxsdp-env.sh"

mkdir -p "$IMG/local/snippets" "$IMG/local/opt_scripts"
cp "$HERE"/qnx/opt_scripts/* "$IMG/local/opt_scripts/"
MODEL_ABS=$(readlink -f "$MODEL")
for f in "$HERE"/qnx/snippets/*.custom; do
  sed -e "s|@STAGE@|$STAGE|g" -e "s|@MODEL@|$MODEL_ABS|g" "$f" > "$IMG/local/snippets/$(basename "$f")"
done

cd "$IMG"
# 4 vCPUs: cpu0 for the servo, 1-3 for llama.cpp. SSH key lets scripts log in as root.
# --ssh-ident takes the PUBLIC key; mkqnximage copies that file verbatim into
# /data/home/root/.ssh/authorized_keys, so never pass the private key here.
SSH_KEY=${SSH_KEY:-$HOME/.ssh/id_ed25519.pub}
case "$SSH_KEY" in *.pub) ;; *) echo "SSH_KEY must be a .pub file" >&2; exit 1;; esac
SYS_OPTS=${SYS_OPTS:-}
# llm:0xe = CPUs 1-3, the cluster devllm --avoid-cpu 0 joins (QNX 8.0 runmasks
# must match a cluster). Change it together with QNX_SMP if you use more vCPUs.
LLM_CLUSTER=${LLM_CLUSTER:-llm:0xe}
mkqnximage --type=qemu --arch=x86_64 --hostname=qnx-llm \
  --ssh-ident="$SSH_KEY" --clusters="$LLM_CLUSTER" --noprompt $SYS_OPTS --build
ls -la output/
echo "image built in $IMG/output; boot it with docker/run-qemu.sh $IMG/output"
