#!/bin/sh
# Start Forge. Vow's model calls speak the OpenAI API, which Ollama serves both in the cloud
# (ollama.com/v1, needs OLLAMA_API_KEY) and locally (127.0.0.1:11434/v1, no key).
#   sh run.sh                  Ollama Cloud, GLM 5.3
#   sh run.sh local            local Ollama, gemma4:12b-mlx
#   VOW_MODEL=llama3.2 sh run.sh local
# Thinking is off: it made each answer take minutes, and here the compiler does the checking.
set -e
cd "$(dirname "$0")"
VOWC="$(cd ../.. && pwd)/bin/vowc"   # this repo's compiler, not whatever is on PATH
NO_THINKING='{"reasoning_effort":"none"}'
if [ "$1" = local ]; then
  URL="http://127.0.0.1:11434/v1/chat/completions"
  KEY="ollama"
  MODEL="${VOW_MODEL:-gemma4:12b-mlx}"
  curl -s --max-time 3 http://127.0.0.1:11434/api/tags >/dev/null || { echo "Ollama isn't running on 127.0.0.1:11434." >&2; exit 1; }
else
  [ -n "$OLLAMA_API_KEY" ] || { echo "Set OLLAMA_API_KEY first (https://ollama.com/settings/keys), or use: sh run.sh local" >&2; exit 1; }
  URL="https://ollama.com/v1/chat/completions"
  KEY="$OLLAMA_API_KEY"
  MODEL="${VOW_MODEL:-glm-5.3}"
fi
exec env -u ANTHROPIC_API_KEY \
  OPENAI_API_KEY="$KEY" \
  VOW_MODEL_URL="$URL" \
  VOW_MODEL="$MODEL" \
  VOW_MODEL_EXTRA="${VOW_MODEL_EXTRA:-$NO_THINKING}" \
  VOW_MODEL_TIMEOUT="${VOW_MODEL_TIMEOUT:-600}" \
  VOWC="$VOWC" \
  "$VOWC" run main.vow
