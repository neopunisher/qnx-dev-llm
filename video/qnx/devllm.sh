#!/bin/sh
# devllm.sh - (re)start devllm for the video. usage: sh devllm.sh fenced|unfenced
slay -f devllm >/dev/null 2>&1; sleep 1
if [ "$1" = unfenced ]; then a="--avoid-cpu -1 --threads 7"; else a="--avoid-cpu 0 --threads 6"; fi
nohup on -p 10 /system/bin/devllm --model /system/share/llm/model.gguf $a --max-tokens 128 --parallel 16 \
  > /dev/shmem/devllm.log 2>&1 < /dev/null &
waitfor /dev/llm 60 >/dev/null
